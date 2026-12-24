#!/usr/bin/env python3
"""The game's shaders for the Android app: DM_GAME=<id> dmsh_vk.py <captures> <bundle>   (DM_ROOT: the workspace; XLATE: the translator; NDK)

The same translator and jobs as the Metal chain (dmsh_build.py), kept as SPIR-V. Each stage's bindings move to a range of their own, so that the
stages of a pipeline share one descriptor set (vertex from 0, pixel from 64, compute from 0), and every module must pass the NDK's spirv-val.

The bundle, as gfx/nvn/vk/vk_shader.c reads it: "DMVK", version 1, the number of entries (u32), the entries by ascending key, then the modules and
reflections they point at, each at a 4-byte boundary and stored once. A reflection: the numbers of bindings, vertex inputs, pixel outputs and
bytes of constants (u16), the workgroup (3 u16), 0; the bindings; location and type of the inputs, then of the outputs (u8 each); the constants."""
import ast
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import NamedTuple, NotRequired, TypedDict, cast

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import dmsh_chain

DM_ROOT = Path(os.environ.get('DM_ROOT') or Path.home() / 'dm-work')
SPIRV_VAL = Path(os.environ.get('NDK', '/opt/homebrew/share/android-ndk')) / 'shader-tools/darwin-x86_64/spirv-val'
XLATE = os.environ.get('XLATE', str(DM_ROOT / 'build/gfx/dmsh_xlate/dmsh_xlate'))
SHIFT = {'vs': 0, 'ps': 64, 'cs': 0}
STAGE_NO = {'vs': 0, 'ps': 1, 'cs': 5}
STORAGE_TABLE = {'vs': 0x110, 'cs': 0x310, 'ps': 0x510}   # where a stage's storage buffers lie in constant bank 0
SUBGROUP = 128      # Adreno's waves are 64 or 128 lanes: for 128 the translator keeps Maxwell's warps of 32 inside a wave, which holds for 64 too
GATHER_BIAS = 8     # gathers move 1/512 of a texel off the texel's edge, where Adreno rounds the other way from Maxwell
ENTRY = '<QIIIII'   # key, stage, offset and size of the module, offset and size of the reflection
MAGIC = b'DMVK' + struct.pack('<I', 1)
# Kinds of bindings (vk_shader.h) and Vulkan's descriptor types
K_CBUF, K_SUPPORT, K_C1, K_C0, K_C2, K_SBUF, K_TEX, K_IMG, K_TBUF, K_TEXI = range(1, 11)
D_COMBINED, D_STORAGE_IMAGE, D_UNIFORM_TEXEL, D_STORAGE_TEXEL, D_UNIFORM_BUFFER, D_STORAGE_BUFFER = 1, 3, 4, 5, 6, 7
DRIVER_BANKS = {0: K_C0, 1: K_C1, 2: K_C2}
# The dimension a texture is declared with, by spirv-cross's name for its sampler
DIMENSIONS = ('sampler2D', 'sampler2DArray', 'samplerCube', 'samplerCubeArray', 'sampler3D', 'sampler1D', 'sampler1DArray', 'sampler2DMS',
              'sampler2DMSArray')
COMPONENTS = {'v': 0, 'f': 0, 'u': 1, 'i': 2}   # float, unsigned or signed: the first letter of vec4, float, uvec4, uint, ivec4, int

Decoded = tuple[int | None, int | None, int]   # texture slot, sampler slot, whether the sampler is separate
Places = list[tuple[int, int]]   # locations and their component types
Decode = Callable[[str], Decoded | None]


class Binding(NamedTuple):
    kind: int
    descriptor: int
    binding: int
    length: int   # of an array of them
    slot: int
    sampler: int
    written: int
    separate: int
    dimension: int


class Resource(TypedDict):
    """One of spirv-cross --reflect"""
    name: str
    type: NotRequired[str]
    binding: int
    location: int
    array: NotRequired[list[int]]


class Reflection(TypedDict, total=False):
    ubos: list[Resource]
    ssbos: list[Resource]
    textures: list[Resource]
    images: list[Resource]
    separate_images: list[Resource]
    separate_samplers: list[Resource]
    inputs: list[Resource]
    outputs: list[Resource]


class StorageBuffer(TypedDict):
    binding: int
    cb_slot: int
    cb_offset: int
    flags: int


class Translated(TypedDict, total=False):
    """The translator's own <key>.res.json"""
    sbufs: list[StorageBuffer]


class Job(TypedDict, total=False):
    subgroup: int
    gather_bias: int
    local: list[int]


@dataclass(frozen=True)
class Made:
    key: str
    stage: str
    module: bytes
    reflection: bytes


@dataclass(frozen=True)
class Failed:
    key: str
    step: str
    reason: str


def game_ns(game: str) -> dict[str, object]:
    """dmsh_build.py's functions with the game's handle tables. That file builds when it is imported, so its definitions are taken out of it"""
    profile = json.loads((HERE.parent.parent / 'games' / game / 'game.json').read_text())
    tables = {kind: [int(base, 16), count] for kind, (base, count) in profile['nvn_c2'].items()}
    names: dict[str, object] = {'C2': tables, 'DEPTH': profile['depth_mode'], 'stage_of': {}, 'dmsh_chain': dmsh_chain}
    for kind, (base, count) in tables.items():
        names |= {f'{kind.upper()}_BASE': base, f'{kind.upper()}_END': base + 8 * count}
    wanted = ('job_for', 'decode_tex', 'xlate_identity', 'xlate_share')
    source = ast.parse((HERE / 'dmsh_build.py').read_text())
    source.body = [node for node in source.body if isinstance(node, ast.Import) or isinstance(node, ast.FunctionDef) and node.name in wanted]
    exec(compile(source, 'dmsh_build.py', 'exec'), names)
    IMAGE_TABLE[:] = tables['img']
    return names


IMAGE_TABLE = [0, 0]   # offset and slots; game_ns sets it


def stage_of(code: bytes) -> str:
    if code[:4] != bytes.fromhex('78563412'):
        return 'cs'
    word = struct.unpack_from('<I', code, 0x30)[0]   # the header's first word: its type, the shader's type
    return {(1, 1): 'vs', (2, 5): 'ps'}[word & 0x1F, word >> 10 & 0xF]


def captures(folder: Path) -> dict[str, tuple[str, bytes]]:
    """Each shader's stage and its record as dmsh_build.py makes it: 0x38 empty bytes, the code, the control section"""
    found: dict[str, tuple[str, bytes]] = {}
    for path in sorted(folder.glob('*.ctl')):
        control, code = path.read_bytes(), path.with_suffix('.data').read_bytes()
        found[path.stem] = stage_of(code), bytes(0x38) + code[:struct.unpack_from('<I', control, 0x704)[0]] + control
    return found


def patch_module(module: bytes, shift: int) -> bytes:
    """The module with its bindings moved, and with the capabilities that images of no declared format need, which the translator leaves out"""
    words = list(struct.unpack(f'<{len(module) // 4}I', module))
    capabilities: dict[int, int] = {}
    formatless = False
    at = 5
    while at < len(words):
        size, operation = words[at] >> 16, words[at] & 0xFFFF
        if operation == 71 and words[at + 2] == 33:   # OpDecorate Binding
            words[at + 3] += shift
        elif operation == 17:   # OpCapability
            capabilities[words[at + 1]] = at
        elif operation == 25 and words[at + 7:at + 9] == [2, 0]:   # OpTypeImage of a storage image, format unknown
            formatless = True
        at += size
    missing = [capability for capability in (55, 56) if formatless and capability not in capabilities]   # StorageImageRead / WriteWithoutFormat
    first = min(capabilities.values(), default=5)
    words[first:first] = [word for capability in missing for word in (2 << 16 | 17, capability)]
    return struct.pack(f'<{len(words)}I', *words)


def dim_of(declared: str) -> int:
    name = re.sub(r'^[iu]?(image|sampler)', 'sampler', declared.removesuffix('Shadow'))
    return DIMENSIONS.index(name) if name in DIMENSIONS else 0


def image_slot(name: str) -> int | None:
    """The slot of an image a compute shader names as a texture: from its handle's place in the image table"""
    found = re.match(r'[a-z]+_[ti]\w*?_(?:cb\d+|tcb)_([0-9A-F]+)', name)
    offset = (int(found[1], 16) & 0x3FFF) * 4 - IMAGE_TABLE[0] if found else -1
    return offset // 8 if offset % 8 == 0 and 0 <= offset < 8 * IMAGE_TABLE[1] else None


def uniform(entry: Resource) -> Binding | None:
    count = entry.get('array', [1])[0]
    if entry['name'] == 'support_buffer':
        return Binding(K_SUPPORT, D_UNIFORM_BUFFER, entry['binding'], count, -1, -1, 0, 0, 0)
    bank = re.fullmatch(r'[a-z]+_c(\d+)', entry['name'])
    if not bank or int(bank[1]) > 16:
        return None
    kind, slot = (DRIVER_BANKS[int(bank[1])], -1) if int(bank[1]) < 3 else (K_CBUF, int(bank[1]) - 3)
    return Binding(kind, D_UNIFORM_BUFFER, entry['binding'], count, slot, -1, 0, 0, 0)


def storage(entry: Resource, stage: str, translated: Translated) -> Binding:
    """Its slot is told by where the shader reads its address: the stage's table in constant bank 0"""
    slot, written = -1, 1
    for buffer in translated.get('sbufs', []):
        if buffer['binding'] == entry['binding'] - SHIFT[stage]:
            offset = buffer['cb_offset'] * 4 - STORAGE_TABLE[stage] if buffer['cb_slot'] == 0 else -1
            slot = offset // 16 if 0 <= offset < 0x100 and offset % 16 == 0 else -1
            written = buffer['flags'] & 1
    return Binding(K_SBUF, D_STORAGE_BUFFER, entry['binding'], entry.get('array', [1])[0], slot, -1, written, 0, 0)


def texture(entry: Resource, decode: Decode) -> Binding | None:
    declared, count = entry.get('type', ''), entry.get('array', [1])[0]
    slot, sampler, separate = decode(entry['name']) or (None, None, 0)
    if slot is None:   # sampled through an image's handle
        slot = image_slot(entry['name'])
        return None if slot is None else Binding(K_TEXI, D_COMBINED, entry['binding'], count, slot, -1, 0, 0, dim_of(declared))
    if declared.endswith('Buffer'):
        return Binding(K_TBUF, D_UNIFORM_TEXEL, entry['binding'], count, slot, -1, 0, 0, 0)
    sampler = sampler if separate and sampler is not None else -1
    return Binding(K_TEX, D_COMBINED, entry['binding'], count, slot, sampler, 0, separate, dim_of(declared))


def image(entry: Resource, decode: Decode) -> Binding | None:
    decoded, declared = decode(entry['name']), entry.get('type', '')
    slot = decoded[0] if decoded and re.match(r'[a-z]+_i', entry['name']) else image_slot(entry['name'])
    descriptor = D_STORAGE_TEXEL if declared.endswith('Buffer') else D_STORAGE_IMAGE
    return None if slot is None else Binding(K_IMG, descriptor, entry['binding'], entry.get('array', [1])[0], slot, -1, 1, 0, dim_of(declared))


def places(entries: list[Resource]) -> Places:
    return [(entry['location'], COMPONENTS.get(entry.get('type', 'v')[0], 0)) for entry in entries if 'location' in entry]


def reflect(key: str, stage: str, module: bytes, translated: Translated, decode: Decode) -> tuple[list[Binding], Places, Places, list[str]]:
    """The bindings of a patched module, a vertex shader's inputs, a pixel shader's outputs, and the names of bindings nobody can fill"""
    done = subprocess.run(['spirv-cross', '-', '--reflect'], input=module, capture_output=True, check=False)
    if done.returncode:
        raise ValueError(f'{key}: spirv-cross: {done.stderr.decode()}')
    found = cast(Reflection, json.loads(done.stdout))
    bindings = [*((entry, uniform(entry)) for entry in found.get('ubos', [])),
                *((entry, storage(entry, stage, translated)) for entry in found.get('ssbos', [])),
                *((entry, texture(entry, decode)) for entry in found.get('textures', [])),
                *((entry, image(entry, decode)) for entry in found.get('images', []))]
    unknown = [entry['name'] for entry, binding in bindings if binding is None]
    unknown += [entry['name'] for entry in found.get('separate_images', []) + found.get('separate_samplers', [])]
    return ([binding for _, binding in bindings if binding], places(found.get('inputs', [])) if stage == 'vs' else [],
            places(found.get('outputs', [])) if stage == 'ps' else [], unknown)


def pack_refl(bindings: list[Binding], inputs: Places, outputs: Places, constants: bytes, local: list[int] | None) -> bytes:
    head = struct.pack('<8H', len(bindings), len(inputs), len(outputs), len(constants), *(local or (0, 0, 0)), 0)
    return head + b''.join(struct.pack('<BBHHhhBBH', *binding) for binding in bindings) + b''.join(map(bytes, inputs + outputs)) + constants


def pack_bundle(shaders: list[tuple[int, int, bytes, bytes]]) -> bytes:
    """Key, stage, module and reflection of each shader; the same bytes are stored once"""
    entries, blobs = b'', bytearray()
    start = len(MAGIC) + 4 + struct.calcsize(ENTRY) * len(shaders)
    kept: dict[bytes, int] = {}

    def put(blob: bytes) -> int:
        if blob not in kept:
            kept[blob] = start + len(blobs)
            blobs.extend(blob + bytes(-len(blob) % 4))
        return kept[blob]

    for key, stage, module, reflection in sorted(shaders):
        entries += struct.pack(ENTRY, key, stage, put(module), len(module), put(reflection), len(reflection))
    return MAGIC + struct.pack('<I', len(shaders)) + entries + blobs


class Translator:
    def __init__(self, game: str, shaders: dict[str, tuple[str, bytes]], work: Path) -> None:
        self.shaders, self.work = shaders, work
        names = game_ns(game)
        cast(dict[str, str], names['stage_of']).update({key: stage for key, (stage, _) in shaders.items()})
        self.decode = cast(Decode, names['decode_tex'])
        self.job_for = cast(Callable[[str, bytes, str], tuple[Job, bytes]], names['job_for'])
        self.share = cast(Callable[[list[str], dict[str, Job], str, dict[str, str]], tuple[list[str], Callable[[], int]]], names['xlate_share'])
        self.jobs: dict[str, Job] = {}
        self.constants: dict[str, bytes] = {}
        self.errors: dict[str, str] = {}

    def translate(self, keys: list[str]) -> None:
        jobs = self.work / f'job_{keys[0]}.json'
        jobs.write_text(json.dumps([self.jobs[key] for key in keys]))
        runtime = {'DOTNET_ROOT': '/opt/homebrew/opt/dotnet/libexec'} | os.environ
        done = subprocess.run([XLATE, str(jobs), str(self.work)], capture_output=True, text=True, env=runtime, check=False)
        self.errors |= dict(re.findall(r'^\[red\] (\w+): (.*)', done.stderr, re.M))

    def finish(self, key: str) -> Made | Failed:
        stage, made = self.shaders[key][0], self.work / f'{key}.spv'
        if not made.exists():
            return Failed(key, 'translation', self.errors.get(key, 'no module'))
        module = patch_module(made.read_bytes(), SHIFT[stage])
        checked = subprocess.run([str(SPIRV_VAL), '--target-env', 'vulkan1.3', '-'], input=module, capture_output=True, check=False)
        if checked.returncode:
            return Failed(key, 'spirv-val', (checked.stderr or checked.stdout).decode(errors='replace').strip())
        translated = cast(Translated, json.loads((self.work / f'{key}.res.json').read_text()))
        bindings, inputs, outputs, unknown = reflect(key, stage, module, translated, self.decode)
        if unknown:
            return Failed(key, 'unknown bindings', ' '.join(unknown))
        return Made(key, stage, module, pack_refl(bindings, inputs, outputs, self.constants[key], self.jobs[key].get('local')))

    def run(self) -> list[Made | Failed]:
        for key, (_, record) in self.shaders.items():
            job, self.constants[key] = self.job_for(key, record, str(self.work))
            self.jobs[key] = job | Job(subgroup=SUBGROUP, gather_bias=GATHER_BIAS)
        keys = sorted(self.jobs)
        different, spread = self.share(keys, self.jobs, str(self.work), self.errors)   # one translation for shaders the translator cannot tell apart
        workers = os.cpu_count() or 8
        with ThreadPoolExecutor(workers) as pool:
            list(pool.map(self.translate, [part for i in range(workers) if (part := different[i::workers])]))
            spread()
            return list(pool.map(self.finish, keys))


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    target = Path(sys.argv[2])
    with tempfile.TemporaryDirectory() as work:
        results = Translator(os.environ.get('DM_GAME', 'manosaba'), captures(Path(sys.argv[1])), Path(work)).run()
    failed = [result for result in results if isinstance(result, Failed)]
    for result in failed[:10]:
        print(f'[red] {result.key}: {result.step}: {result.reason[:200]}')
    made = [(int(result.key, 16), STAGE_NO[result.stage], result.module, result.reflection) for result in results if isinstance(result, Made)]
    target.write_bytes(pack_bundle(made))
    print(f'{target}: {len(made)} shaders, {target.stat().st_size / 1e6:.1f} MB; failed: {dict(Counter(result.step for result in failed)) or "none"}')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
