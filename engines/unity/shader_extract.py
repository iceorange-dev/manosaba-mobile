#!/usr/bin/env python3
"""Every Switch shader of a Unity game, read from its files: shader_extract.py <RomFS/Data> <main NSO> <output folder>   (needs UnityPy)

Writes <key>.ctl (the 0x880-byte control section NVN takes) and <key>.data (the code), where key is the first 16 hex digits of the SHA-256 over
both, as the host computes it from what the game passes to nvnProgramSetShaders; and index.tsv, which names each key's sources. The sources:
Shader objects (the Switch platform's blob of every variant), ComputeShader objects, and the shaders embedded in main."""
# pyright: standard, reportMissingImports=false
# (UnityPy and lz4 have no type information)
import hashlib
import struct
import sys
from collections import Counter
from collections.abc import Iterator
from dataclasses import dataclass, field
from pathlib import Path
from typing import TypedDict, cast

import lz4.block
import UnityPy

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent / 'tools'))

import nso

CONTROL = bytes.fromhex('34127698')   # the first bytes of a control section
CONTROL_SIZE = 0x880
SWITCH = 19                      # ShaderCompilerPlatform
SUBPROGRAM_VERSION = 202012090   # Unity 6000.0
STAGES = {0: 'vs', 1: 'ps', 5: 'cs'}   # NVN's numbers; the translator has no other stages
PROGRAMS = ('progVertex', 'progFragment', 'progGeometry', 'progHull', 'progDomain', 'progRayTracing')


class SubProgram(TypedDict):
    m_BlobIndex: int


class Program(TypedDict):
    m_PlayerSubPrograms: list[list[SubProgram]]


class Form(TypedDict):
    m_Name: str
    m_SubShaders: list[dict[str, list[dict[str, Program]]]]


class ShaderTree(TypedDict):
    m_ParsedForm: Form
    platforms: list[int]
    offsets: list[list[int]]
    compressedLengths: list[list[int]]
    decompressedLengths: list[list[int]]
    compressedBlob: list[int]


class Variant(TypedDict):
    code: list[int]


class Kernel(TypedDict):
    name: str
    uniqueVariants: list[Variant]


class KernelSet(TypedDict):
    kernels: list[Kernel]


class ComputeTree(TypedDict):
    m_Name: str
    variants: list[KernelSet]


@dataclass
class Shaders:
    found: dict[str, tuple[int, bytes, bytes]] = field(default_factory=dict[str, tuple[int, bytes, bytes]])   # key: stage, control section, code
    sources: dict[str, list[str]] = field(default_factory=dict[str, list[str]])
    skipped: Counter[str] = field(default_factory=Counter[str])

    def add(self, stage: int, record: bytes, where: str) -> None:
        """record: a control section and the code behind it"""
        control, code = record[:CONTROL_SIZE], record[CONTROL_SIZE:]
        if control[:4] != CONTROL or nso.u32(control, 0x704) != len(code):
            raise ValueError(f'{where}: not a control section with its code')
        if stage not in STAGES:
            self.skipped[f'stage {stage}'] += 1
            return
        key = hashlib.sha256(record).hexdigest()[:16]
        self.found[key] = stage, control, code
        self.sources.setdefault(key, []).append(where)

    def add_program(self, program: bytes, where: str) -> None:
        """Unity's container: for each of six stages an unused word, the record's offset (or -1), its control section's and its code's length"""
        table = struct.unpack_from('<24i', program)
        for stage in range(6):
            offset, control, code = table[6 + stage], table[12 + stage], table[18 + stage]
            if offset >= 0:
                self.add(stage, program[0x60 + offset:0x60 + offset + control + code], where)


def subprogram(blob: bytes, offset: int, where: str) -> tuple[bytes, str]:
    """An entry of the platform's blob: version, type, 16 bytes of counts, the keywords, the program"""
    if struct.unpack_from('<i', blob, offset)[0] != SUBPROGRAM_VERSION:
        raise ValueError(f'{where}: a subprogram of another Unity version')
    at, keywords = offset + 28, list[str]()
    for _ in range(nso.u32(blob, offset + 24)):
        size = nso.u32(blob, at)
        keywords.append(blob[at + 4:at + 4 + size].decode())
        at += 4 + size + 3 & ~3
    return blob[at + 4:at + 4 + nso.u32(blob, at)], ' '.join(keywords)


def blob_indices(form: Form) -> Iterator[int]:
    for shader in form['m_SubShaders']:
        for one in shader['m_Passes']:
            for kind in PROGRAMS:
                for tier in one[kind]['m_PlayerSubPrograms']:
                    yield from (variant['m_BlobIndex'] for variant in tier)


def add_shader(shaders: Shaders, tree: ShaderTree, file: str) -> None:
    where = f'{file}\t{tree["m_ParsedForm"]["m_Name"]}'
    if SWITCH not in tree['platforms']:
        shaders.skipped['shader without a Switch platform'] += 1
        return
    platform, packed = tree['platforms'].index(SWITCH), bytes(tree['compressedBlob'])
    sizes = zip(tree['offsets'][platform], tree['compressedLengths'][platform], tree['decompressedLengths'][platform], strict=True)
    segments = [lz4.block.decompress(packed[offset:offset + size], uncompressed_size=full) for offset, size, full in sizes]
    entries = list(struct.iter_unpack('<3i', segments[0][4:4 + 12 * nso.u32(segments[0], 0)]))   # offset, length, segment
    for index in blob_indices(tree['m_ParsedForm']):
        offset, _, segment = entries[index]
        program, keywords = subprogram(segments[segment], offset, where)
        shaders.add_program(program, f'{where}\t{keywords}')


def add_compute(shaders: Shaders, tree: ComputeTree, file: str) -> None:
    for variants in tree['variants']:
        for kernel in variants['kernels']:
            for variant in kernel['uniqueVariants']:
                shaders.add_program(bytes(variant['code']), f'{file}\t{tree["m_Name"]}\t{kernel["name"]}')


def add_embedded(shaders: Shaders, image: bytes) -> None:
    at = image.find(CONTROL)
    while at >= 0:
        size = CONTROL_SIZE + nso.u32(image, at + 0x704)
        shaders.add(nso.u32(image, at + 0x714), image[at:at + size], f'main+{at:#x}')
        at = image.find(CONTROL, at + size)


def main() -> None:
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    data, module, target = map(Path, sys.argv[1:])
    shaders = Shaders()
    for path in sorted(data.rglob('*', recurse_symlinks=True)):
        if path.suffix in ('.bundle', '.assets') or path.name in ('unity default resources', 'unity_builtin_extra', 'globalgamemanagers'):
            for thing in UnityPy.load(str(path)).objects:
                if thing.type.name == 'Shader':
                    add_shader(shaders, cast(ShaderTree, thing.read_typetree()), str(path.relative_to(data)))
                elif thing.type.name == 'ComputeShader':
                    add_compute(shaders, cast(ComputeTree, thing.read_typetree()), str(path.relative_to(data)))
    add_embedded(shaders, nso.load(module).image)
    target.mkdir(parents=True, exist_ok=True)
    for key, (_, control, code) in shaders.found.items():
        (target / f'{key}.ctl').write_bytes(control)
        (target / f'{key}.data').write_bytes(code)
    index = [f'{key}\t{STAGES[shaders.found[key][0]]}\t{where}\n' for key in sorted(shaders.found) for where in shaders.sources[key]]
    (target / 'index.tsv').write_text(''.join(index))
    stages = Counter(STAGES[stage] for stage, _, _ in shaders.found.values())
    print(f'{target}: {len(shaders.found)} shaders {dict(stages)}; skipped: {dict(shaders.skipped) or "none"}')


if __name__ == '__main__':
    main()
