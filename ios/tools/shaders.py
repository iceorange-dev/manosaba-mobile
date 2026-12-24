"""The shader libraries an app carries: the game's own, and libraries of the same bytes only once."""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.extend(str(Path(__file__).resolve().parent.parent.parent / folder) for folder in ('ios/tools', 'gfx/tools'))

import ios_metal
from problem import Problem


def keys_of(captures: Path) -> list[str]:
    """The game's shaders (engines/unity/shader_extract.py)"""
    return sorted(path.stem for path in captures.glob('*.ctl'))


def pack(keys: list[str], source: Path, target: Path) -> str:
    """Copies each key's library and its reflection. twins.tsv names the library packed in place of another (gfx/nvn/metal/shader.m reads it)"""
    have = {path.name for path in source.glob('*_b.*')}
    if missing := [f'{key}_b' for key in keys if not {f'{key}_b.metallib', f'{key}_b.json'} <= have]:
        raise Problem(f'{len(missing)} shaders are not in {source}, such as {missing[0]}: build them first (gfx/tools/dmsh_build.py with IOSOUT)')
    first: dict[bytes, str] = {}
    twins: dict[str, str] = {}
    target.mkdir(parents=True)
    for key in keys:
        name = f'{key}_b.metallib'
        shutil.copyfile(source / f'{key}_b.json', target / f'{key}_b.json')
        content = (source / name).read_bytes()
        kept = first.setdefault(hashlib.sha256(content).digest(), name)
        if kept == name:
            (target / name).write_bytes(content)
        else:
            twins[name] = kept
    (target / 'twins.tsv').write_text(''.join(f'{name}\t{kept}\n' for name, kept in twins.items()))
    return f'{len(keys)} shaders packed as {len(first)} libraries'


def simulator_flags(command: list[str]) -> list[str]:
    """iOS's compile command for the Simulator, which loads no library built for a device"""
    return ['iphonesimulator' if word == 'iphoneos' else word.replace('-mios-version-min', '-mios-simulator-version-min') for word in command]


def compile_for_simulator(keys: list[str], mac: Path, target: Path) -> None:
    """The Mac's MSL compiled with the Simulator's SDK, as far as target does not hold it already"""
    target.mkdir(parents=True, exist_ok=True)

    def make(key: str) -> None:
        source, library = mac / f'{key}_b.metal', target / f'{key}_b.metallib'
        if library.exists() and library.stat().st_mtime >= source.stat().st_mtime:
            return
        with tempfile.TemporaryDirectory() as folder:
            air, made = Path(folder) / 'x.air', target / f'{key}.part'
            subprocess.run([*simulator_flags(ios_metal.METAL), str(source), '-o', str(air)], check=True)
            subprocess.run([*simulator_flags(ios_metal.METALLIB), str(air), '-o', str(made)], check=True)
        shutil.copyfile(source.with_suffix('.json'), library.with_suffix('.json'))
        made.rename(library)

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(make, keys))
