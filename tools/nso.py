"""A Switch module (NSO): its memory image, function table, symbols and relocations."""
# pyright: standard, reportMissingImports=false
# (lz4 has no type information)
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import NamedTuple

import lz4.block

RELATIVE, ABSOLUTE = 1027, 257   # relocation types; the others here (GLOB_DAT, JUMP_SLOT) are a symbol's address alone
PC_RELATIVE_TABLE = bytes.fromhex('011b033b')   # eh_frame_hdr: version 1, its table of (function, record) as signed words relative to the header


@dataclass(frozen=True)
class Module:
    image: bytes   # the segments at their memory offsets, .bss zero
    build_id: str
    text_end: int
    rodata: int
    data: int


class Symbol(NamedTuple):
    address: int
    size: int
    name: str
    defined: bool


class Relocation(NamedTuple):
    offset: int
    kind: int
    symbol: Symbol | None
    addend: int


def u32(image: bytes | bytearray, offset: int) -> int:
    return int.from_bytes(image[offset:offset + 4], 'little')


def load(path: Path) -> Module:
    raw = path.read_bytes()
    if raw[:4] != b'NSO0':
        raise ValueError(f'{path} is not an NSO')
    compressed = u32(raw, 0xC)
    segments = [struct.unpack_from('<III', raw, 0x10 + 0x10 * i) for i in range(3)]   # file offset, memory offset, size
    stored = struct.unpack_from('<III', raw, 0x60)
    image = bytearray(segments[2][1] + segments[2][2] + u32(raw, 0x3C))
    for i, (offset, address, size) in enumerate(segments):
        body = raw[offset:offset + stored[i]]
        image[address:address + size] = lz4.block.decompress(body, uncompressed_size=size) if compressed >> i & 1 else body
    return Module(bytes(image), raw[0x40:0x50].hex(), segments[0][2], segments[1][1], segments[2][1])


def mod0(image: bytes, field: int) -> int:
    """The address a field of the MOD0 header names, relative to the header"""
    header = u32(image, 4)
    if image[header:header + 4] != b'MOD0':
        raise ValueError('no MOD0 header')
    return header + struct.unpack_from('<i', image, header + field)[0]


def function_starts(module: Module) -> list[int]:
    table = mod0(module.image, 16)
    if module.image[table:table + 4] != PC_RELATIVE_TABLE:
        raise ValueError('eh_frame_hdr in an encoding not seen before')
    rows = module.image[table + 12:table + 12 + 8 * u32(module.image, table + 8)]
    return sorted({table + start for start, _ in struct.iter_unpack('<ii', rows) if table + start < module.text_end})


def dynamic(image: bytes) -> dict[int, int]:
    tags: dict[int, int] = {}
    start = mod0(image, 4)
    for tag, value in struct.iter_unpack('<qQ', image[start:start + 16 * 64]):
        if tag == 0:
            break
        tags.setdefault(tag, value)
    return tags


def symbols(image: bytes) -> list[Symbol]:
    tags = dynamic(image)
    strings, table = tags[5], tags[6]   # (the string table follows the symbols)

    def name(offset: int) -> str:
        return image[strings + offset:image.index(b'\0', strings + offset)].decode()

    rows = struct.iter_unpack('<IBBHQQ', image[table:table + (strings - table) // 24 * 24])
    return [Symbol(value, size, name(at), section != 0) for at, _, _, section, value, size in rows]


def relocations(image: bytes) -> list[Relocation]:
    tags, names = dynamic(image), symbols(image)
    found: list[Relocation] = []
    for table, size in ((tags.get(7, 0), tags.get(8, 0)), (tags.get(23, 0), tags.get(2, 0))):   # RELA, then the PLT's
        for offset, info, addend in struct.iter_unpack('<QQq', image[table:table + size]):
            found.append(Relocation(offset, info & 0xFFFFFFFF, names[info >> 32] if info >> 32 else None, addend))
    return found
