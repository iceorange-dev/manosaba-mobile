"""tools/sdis.py on a small image: names of functions, of imports behind their stubs and of offsets; callers; the pairs that make an address."""
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import a64
import nso
import sdis

TEXT_END, HEADER, SYMBOLS, SLOTS, FUNCTIONS = 0x400, 0x500, 0x600, 0x700, 0x800


def image() -> bytes:
    """f at 0x100, a function without a name at 0x180 that makes 0x1040 and calls f and the import, whose stub is at 0x200"""
    data = bytearray(0x1000)

    def put(at: int, *words: int) -> None:
        data[at:at + 4 * len(words)] = struct.pack(f'<{len(words)}I', *words)

    put(4, 8)
    data[8:12] = b'MOD0'
    struct.pack_into('<i', data, 12, HEADER - 8)
    struct.pack_into('<i', data, 24, FUNCTIONS - 8)
    call = 0x80000000
    put(0x100, a64.RET)
    put(0x180, a64.adrp(1, 0x180, 0x1040), a64.add_immediate(1, 1, 0x40), a64.b(0x188, 0x100) | call, a64.b(0x18C, 0x200) | call, a64.RET)
    put(0x200, a64.adrp(16, 0x200, SLOTS), a64.load(17, 16, SLOTS), a64.add_immediate(16, 16, SLOTS), 0xD61F0220)
    names = b'\0f\0imported\0'
    table = bytes(24) + struct.pack('<IBBHQQ', 1, 0x12, 0, 1, 0x100, 4) + struct.pack('<IBBHQQ', 3, 0x12, 0, 0, 0, 0)
    data[SYMBOLS:SYMBOLS + len(table + names)] = table + names
    struct.pack_into('<QQq', data, 0xA00, SLOTS, 2 << 32 | 1026, 0)
    struct.pack_into('<10q', data, HEADER, 6, SYMBOLS, 5, SYMBOLS + len(table), 23, 0xA00, 2, 24, 0, 0)
    rows = b''.join(struct.pack('<ii', at - FUNCTIONS, 0) for at in (0x100, 0x180))
    data[FUNCTIONS:FUNCTIONS + 28] = nso.PC_RELATIVE_TABLE + struct.pack('<II', 0, 2) + rows
    return bytes(data)


class Disassembler(unittest.TestCase):
    def setUp(self) -> None:
        self.reader = sdis.Reader(nso.Module(image(), '', TEXT_END, TEXT_END, HEADER))

    def test_names(self) -> None:
        names = list(self.reader.sym('0x100', '0x104', '0x188', '0x200'))
        self.assertEqual(names, ['0x100  f', '0x104  f + 0x4', '0x188  sub_180 + 0x8', '0x200  imported (import)'])
        self.assertEqual([line.partition(';')[2] for line in self.reader.dis('0x188', '2')], [' f', ' imported (import)'])
        self.assertEqual(list(self.reader.find('f')), ['0x100  f'])

    def test_references(self) -> None:
        self.assertEqual(list(self.reader.callers('f')), ['0x188  sub_180 + 0x8'])
        self.assertEqual(list(self.reader.xref('0x1040')), ['0x184  sub_180 + 0x4'])


if __name__ == '__main__':
    unittest.main()
