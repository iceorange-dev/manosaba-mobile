#!/usr/bin/env python3
"""Runs the tests in parallel: tools/test.py [-k NAME] [suite ...]   (suites: host gfx tex tools; default all)

A C or Objective-C test is one file, t_*.c or t_*.m, that exits with 0 when it passes. Its first lines say what else it needs:
  // link: <file ...>          linked with it: files beside it, paths from the repository, or @metal (the graphics sources)
  // before: <shell command>                run first in the test's build folder ($REPO: the repository, $TEST: the built test)
  // run: [NAME=value ...] [-- argument ...]   one line a run; none: one run without arguments
A source the test includes itself is left out of what is linked. The tools' tests are Python files; they run in the workspace's venv ($DM_PY)."""
import argparse
import os
import re
import shlex
import subprocess
import sys
from collections.abc import Callable, Iterable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import assert_never

REPO = Path(__file__).resolve().parent.parent
BUILD = REPO / 'build/tests'
FRAMEWORKS = ('Foundation', 'Metal', 'MetalFX', 'QuartzCore', 'ImageIO', 'CoreGraphics', 'UniformTypeIdentifiers', 'AudioToolbox', 'CoreAudio',
              'CoreFoundation', 'AVFoundation', 'CoreMedia', 'CoreVideo', 'Network')
FLAGS = ('-O1', '-g', '-Wall', '-Wno-unused-function', '-Wno-deprecated-declarations', '-I', 'host', '-I', 'gfx/nvn/include')
UNDEFINED = ('-fsanitize=undefined', '-fno-sanitize-recover=undefined')   # for the host's tests: they parse outside input
HOST_STACK = ('host/runtime/crash.c', 'host/runtime/plat_apple.c', 'host/runtime/hstack.S', 'host/runtime/hstack.c')
METAL = ('gfx/nvn/nvn_tex.c', 'gfx/nvn/metal/*.m', 'gfx/nvn/core/*.c', 'gfx/tex/*.c')
SUITES = {'host': 'host/tests', 'gfx': 'gfx/tests', 'tex': 'gfx/tex/tests', 'tools': 'tools/tests'}


@dataclass(frozen=True)
class Run:
    env: dict[str, str]
    args: tuple[str, ...]


@dataclass(frozen=True)
class CTest:
    source: Path
    suite: str
    links: tuple[Path, ...]
    before: tuple[str, ...]
    runs: tuple[Run, ...]


@dataclass(frozen=True)
class PythonTest:
    source: Path


Test = CTest | PythonTest


@dataclass(frozen=True)
class Failed:
    name: str
    output: str


def object_of(suite: str, source: Path) -> Path:
    return BUILD / suite / f'{source.name}.o'


def clang(suite: str, source: Path, output: Path) -> list[str]:
    extra = (*(UNDEFINED if suite == 'host' else ()), *(('-fobjc-arc',) if source.suffix == '.m' else ()))
    return ['clang', *FLAGS, *extra, '-o', str(output), str(source)]


def linked(word: str, beside: Path) -> list[Path]:
    if word == '@metal':
        return [*sorted(path for pattern in METAL for path in REPO.glob(pattern)), *(REPO / path for path in HOST_STACK)]
    return [beside / word if (beside / word).exists() else REPO / word]


def parse_run(line: str) -> Run:
    settings, _, arguments = line.partition('--')
    return Run(dict(word.split('=', 1) for word in shlex.split(settings)), tuple(shlex.split(arguments)))


def load(source: Path, suite: str) -> Test | None:
    """None for a file that is no test by itself"""
    text = source.read_text()
    if source.suffix == '.py':
        return PythonTest(source)
    if not re.search(r'^int main\(', text, re.M):
        return None
    head = re.match(r'(?:// (?:link|before|run):.*\n)*', text)
    lines = [line[3:].partition(': ') for line in (head[0] if head else '').splitlines()]
    included = {Path(name).name for name in re.findall(r'^#include "([^"]+\.[cm])"', text, re.M)}
    links = [path for kind, _, words in lines if kind == 'link' for word in words.split() for path in linked(word, source.parent)]
    before = tuple(words for kind, _, words in lines if kind == 'before')
    runs = tuple(parse_run(words) for kind, _, words in lines if kind == 'run') or (Run({}, ()),)
    return CTest(source, suite, tuple(path for path in links if path.name not in included), before, runs)


def failure(name: str, command: list[str], env: dict[str, str] | None = None, timeout: int = 300) -> Failed | None:
    try:
        done = subprocess.run(command, cwd=REPO, env=os.environ | (env or {}), capture_output=True, text=True, errors='replace', timeout=timeout,
                              check=False)
    except subprocess.TimeoutExpired:
        return Failed(name, f'no end after {timeout} s')
    return Failed(name, (done.stdout + done.stderr)[-3000:]) if done.returncode else None


def compile_object(suite: str, source: Path) -> Failed | None:
    return failure(f'{source.name}: build', [*clang(suite, source, object_of(suite, source)), '-c'])


def run_c(test: CTest) -> Failed | None:
    folder = BUILD / test.suite
    program, name = folder / test.source.stem, test.source.name
    frameworks = [word for framework in FRAMEWORKS for word in ('-framework', framework)]
    objects = [str(object_of(test.suite, path)) for path in test.links]
    steps: list[tuple[str, list[str], dict[str, str]]] = [
        (f'{name}: build', [*clang(test.suite, test.source, program), *objects, '-Wl,-dead_strip', *frameworks], {})]
    settings = {'TMPDIR': str(folder), 'REPO': str(REPO), 'TEST': str(program)}
    steps += [(f'{name}: {line}', ['sh', '-ec', f'cd "$TMPDIR"; {line}'], settings) for line in test.before]
    for run in test.runs:
        title = ' '.join([name, *(f'{key}={value}' for key, value in run.env.items()), *run.args])
        steps.append((title, [str(program), *(word.replace('$TMPDIR', str(folder)) for word in run.args)], {'TMPDIR': str(folder)} | run.env))
    return next((bad for step in steps if (bad := failure(*step))), None)


def python() -> str:
    """The tools' tests need capstone, lz4 and unicorn (tools/requirements.txt)"""
    root = Path(os.environ.get('DM_ROOT') or Path.home() / 'dm-work')
    venv = Path(os.environ.get('DM_PY') or root / 'build/cache/dm/venv/bin/python')
    return str(venv) if venv.exists() else sys.executable


def run_test(test: Test) -> Failed | None:
    match test:
        case CTest():
            return run_c(test)
        case PythonTest(source):
            return failure(source.name, [python(), '-I', str(source)])
        case _:
            assert_never(test)


def failures[T](pool: ThreadPoolExecutor, step: Callable[[T], Failed | None], items: Iterable[T]) -> list[Failed]:
    return [bad for bad in pool.map(step, items) if bad]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('suites', nargs='*', default=list(SUITES))
    parser.add_argument('-k', default='', metavar='NAME')
    options = parser.parse_args()
    files = [(path, suite) for suite in options.suites for path in sorted((REPO / SUITES[suite]).glob('t_*.*')) if options.k in path.name]
    wanted = [(path, suite) for path, suite in files if path.suffix in ('.c', '.m') or suite == 'tools' and path.suffix == '.py']
    tests = [test for path, suite in wanted if (test := load(path, suite))]
    for suite in options.suites:
        (BUILD / suite).mkdir(parents=True, exist_ok=True)
    shared = sorted({(test.suite, path) for test in tests if isinstance(test, CTest) for path in test.links})
    with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) * 2 // 3)) as pool:
        failed = failures(pool, lambda pair: compile_object(*pair), shared) or failures(pool, run_test, tests)
    for bad in failed:
        print(f'✗ {bad.name}\n{bad.output}\n')
    print(f'{len(tests)} tests, {len(failed)} failed')
    return 1 if failed or not tests else 0


if __name__ == '__main__':
    sys.exit(main())
