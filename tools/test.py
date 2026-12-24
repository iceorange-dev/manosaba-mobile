#!/usr/bin/env python3
"""Builds and runs the C and Objective-C tests, in parallel: tools/test.py [-k NAME] [suite ...]   (suites: host gfx gfx-m3 tex; default all)

A test is one file, t_*.c or t_*.m, that exits with 0 when it passes. Its first lines say what else it needs:
  // link: <file ...>          linked with it: files beside it, paths from the repository, or @metal / @core (the graphics sources)
  // before: <shell command>                run first in the test's build folder ($REPO: the repository, $TEST: the built test)
  // run: [NAME=value ...] [-- argument ...]   one line a run; none: one run without arguments
A source the test includes itself is left out of what is linked."""
from __future__ import annotations

import argparse, os, re, shlex, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FRAMEWORKS = ('Foundation', 'Metal', 'MetalFX', 'QuartzCore', 'ImageIO', 'CoreGraphics', 'UniformTypeIdentifiers', 'AudioToolbox', 'CoreAudio',
              'CoreFoundation', 'AVFoundation', 'CoreMedia', 'CoreVideo', 'Network')
FLAGS = ('-O1', '-g', '-Wall', '-Wno-unused-function', '-Wno-deprecated-declarations', '-DDM_TEST_HOOKS', '-I', 'host', '-I', 'gfx/nvn/include')
HOST_STACK = ('host/runtime/crash.c', 'host/runtime/plat_apple.c', 'host/runtime/hstack.S', 'host/runtime/hstack.c')


@dataclass(frozen=True)
class Suite:
    folder: str
    flags: tuple[str, ...] = ()


SUITES = {
    'host': Suite('host/tests', ('-fsanitize=undefined', '-fno-sanitize-recover=undefined')),   # (they parse outside input)
    'gfx': Suite('gfx/tests'),
    'gfx-m3': Suite('gfx/tests', ('-DDM_NVN_M3=1', '-mmacosx-version-min=15.0')),
    'tex': Suite('gfx/tex/tests'),
}


@dataclass(frozen=True)
class Run:
    env: dict[str, str]
    args: tuple[str, ...]


@dataclass(frozen=True)
class Test:
    source: Path
    suite: str
    links: tuple[Path, ...]
    before: tuple[str, ...]
    runs: tuple[Run, ...]


def object_of(suite: str, source: Path) -> Path:
    return REPO / 'build/tests' / suite / f'{source.name}.o'


def clang(suite: str, source: Path, output: Path) -> list[str]:
    return ['clang', *FLAGS, *SUITES[suite].flags, *(('-fobjc-arc',) if source.suffix == '.m' else ()), '-o', str(output), str(source)]


@dataclass(frozen=True)
class Failed:
    name: str
    output: str


def group(name: str) -> list[Path]:
    match name:
        case '@metal':
            found = [p for pattern in ('gfx/nvn/*.[cm]', 'gfx/nvn/mtl/*.m', 'gfx/nvn/core/*.c', 'gfx/tex/*.[cm]') for p in REPO.glob(pattern)]
            return [p for p in sorted(found) if p.name != 'hle_nvn.c'] + [REPO / p for p in HOST_STACK]
        case '@core':
            return [*sorted((REPO / 'gfx/nvn/core').glob('*.c')), REPO / 'gfx/tests/core_fakes.c', *(REPO / p for p in HOST_STACK[:2])]
        case _:
            raise ValueError(f'unknown group {name}')


def parse_run(line: str) -> Run:
    before, _, after = line.partition('--')
    return Run(dict(word.split('=', 1) for word in shlex.split(before)), tuple(shlex.split(after)))


def load(source: Path, suite: str) -> Test:
    text = source.read_text()
    head = re.match(r'(?:// (?:link|before|run):.*\n)*', text)
    lines = head.group(0).splitlines() if head else []
    included = {Path(name).name for name in re.findall(r'^#include "([^"]+\.[cm])"', text, re.M)}
    links: list[Path] = []
    for word in (w for line in lines if line.startswith('// link:') for w in line[8:].split()):
        links += group(word) if word.startswith('@') else [source.parent / word if (source.parent / word).exists() else REPO / word]
    runs = tuple(parse_run(line[7:]) for line in lines if line.startswith('// run:')) or (Run({}, ()),)
    return Test(source, suite, tuple(p for p in links if p.name not in included),
                tuple(line[10:].strip() for line in lines if line.startswith('// before:')), runs)


def failure(name: str, command: list[str], env: dict[str, str], timeout: int = 300) -> Failed | None:
    try:
        done = subprocess.run(command, cwd=REPO, env=os.environ | env, capture_output=True, text=True, errors='replace', timeout=timeout)
    except subprocess.TimeoutExpired:
        return Failed(name, f'no end after {timeout} s')
    return Failed(name, (done.stdout + done.stderr)[-3000:]) if done.returncode else None


def compile_object(suite: str, source: Path) -> Failed | None:
    return failure(f'{source.name}: build', [*clang(suite, source, object_of(suite, source)), '-c'], {})


def run(test: Test) -> Failed | None:
    folder = str(REPO / 'build/tests' / test.suite)
    program = REPO / folder / test.source.stem
    frameworks = [word for name in FRAMEWORKS for word in ('-framework', name)]
    objects = [str(object_of(test.suite, p)) for p in test.links]
    if bad := failure(f'{test.source.name}: build', [*clang(test.suite, test.source, program), *objects, '-Wl,-dead_strip', *frameworks], {}):
        return bad
    for line in test.before:
        if bad := failure(f'{test.source.name}: {line}', ['sh', '-ec', f'cd "$TMPDIR"; {line}'], {'TMPDIR': folder, 'REPO': str(REPO), 'TEST': str(program)}):
            return bad
    for each in test.runs:
        name = ' '.join([test.source.name, *(f'{k}={v}' for k, v in each.env.items()), *each.args])
        if bad := failure(name, [str(program), *(a.replace('$TMPDIR', folder) for a in each.args)], {'TMPDIR': folder} | each.env):
            return bad
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('suites', nargs='*', default=list(SUITES)); parser.add_argument('-k', default='', metavar='NAME')
    options = parser.parse_args()
    tests = [load(p, suite) for suite in options.suites for p in sorted((REPO / SUITES[suite].folder).glob('t_*.[cm]'))
             if options.k in p.name and re.search(r'^int main\(', p.read_text(), re.M)]
    for suite in options.suites:
        (REPO / 'build/tests' / suite).mkdir(parents=True, exist_ok=True)
    shared = sorted({(t.suite, p) for t in tests for p in t.links})
    with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) * 2 // 3)) as pool:
        failed = [bad for bad in pool.map(lambda each: compile_object(*each), shared) if bad] or [bad for bad in pool.map(run, tests) if bad]
    for bad in failed:
        print(f'✗ {bad.name}\n{bad.output}\n')
    print(f'{len(tests)} tests, {len(failed)} failed')
    return 1 if failed or not tests else 0


if __name__ == '__main__':
    sys.exit(main())
