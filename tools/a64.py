"""AArch64 instructions: what Capstone reads in a word, and the encodings the rewriter and the verifier write."""
# pyright: standard, reportMissingImports=false
# (Capstone has no type information: this module is its boundary)
import re
import struct
from typing import NamedTuple

from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs

SP = 31
NOP, RET = 0xD503201F, 0xD65F03C0
DATA = '.word'   # the mnemonic of a word that is no instruction (data in the text)
CONDITIONAL = ('cbz', 'cbnz', 'tbz', 'tbnz')
_CAPSTONE = Cs(CS_ARCH_ARM64, CS_MODE_ARM)


class Ins(NamedTuple):
    address: int
    word: int
    mnemonic: str
    operands: str

    @property
    def text(self) -> str:
        return f'{self.mnemonic} {self.operands}'.rstrip()

    @property
    def registers(self) -> set[int]:
        """The numbers of the general registers it names"""
        return {int(number) for number in re.findall(r'\b[xw](\d+)\b', self.operands)}

    @property
    def is_branch(self) -> bool:
        """A direct branch other than a call"""
        return self.mnemonic == 'b' or self.is_conditional

    @property
    def is_conditional(self) -> bool:
        return self.mnemonic in CONDITIONAL or self.mnemonic.startswith('b.')

    @property
    def is_pc_relative(self) -> bool:
        """adr, adrp, or a load from beside the code"""
        return self.mnemonic in ('adr', 'adrp') or self.mnemonic.startswith('ldr') and '[' not in self.operands

    @property
    def target(self) -> int:
        """The address a direct branch, adr or adrp names: its last operand"""
        return int(self.operands.rpartition('#')[2], 16)


def decode(code: bytes | bytearray, address: int = 0) -> list[Ins]:
    """One entry a word. Capstone stops at a word it cannot decode; decoding goes on after it"""
    words = struct.unpack(f'<{len(code) // 4}I', code)
    found: list[Ins] = []
    while len(found) < len(words):
        done = len(found)
        for at, _, mnemonic, operands in _CAPSTONE.disasm_lite(bytes(code[4 * done:]), address + 4 * done):
            found.append(Ins(at, words[(at - address) // 4], mnemonic, operands))
        if len(found) < len(words):
            word = words[len(found)]
            found.append(Ins(address + 4 * len(found), word, DATA, f'{word:#010x}'))
    return found


def decode_word(word: int, address: int = 0) -> Ins:
    return decode(word.to_bytes(4, 'little'), address)[0]


def signed(value: int, bits: int) -> int:
    return (value ^ 1 << bits - 1) - (1 << bits - 1)


def branch_target(word: int, address: int) -> int | None:
    """Where a direct branch other than a call goes, read from its bits"""
    if word & 0xFC000000 == 0x14000000:
        return address + 4 * signed(word & 0x3FFFFFF, 26)
    if word & 0xFF000010 == 0x54000000 or word & 0x7E000000 == 0x34000000:   # b.cond, cbz / cbnz
        return address + 4 * signed(word >> 5 & 0x7FFFF, 19)
    if word & 0x7E000000 == 0x36000000:   # tbz / tbnz
        return address + 4 * signed(word >> 5 & 0x3FFF, 14)
    return None


def retarget(word: int, offset: int) -> int:
    """A conditional branch with another distance"""
    bits = 14 if word & 0x7E000000 == 0x36000000 else 19
    mask = (1 << bits) - 1
    return word & ~(mask << 5) | (offset >> 2 & mask) << 5


def b(address: int, target: int) -> int:
    offset = target - address
    if not -(1 << 27) <= offset < 1 << 27:
        raise ValueError(f'branch out of reach: {address:#x} to {target:#x}')
    return 0x14000000 | offset >> 2 & 0x3FFFFFF


def adrp(register: int, address: int, target: int) -> int:
    pages = (target >> 12) - (address >> 12)
    return 0x90000000 | (pages & 3) << 29 | (pages >> 2 & 0x7FFFF) << 5 | register


def add(to: int, first: int, second: int) -> int:
    return 0x8B000000 | second << 16 | first << 5 | to


def add_immediate(to: int, base: int, value: int) -> int:
    """add xt, xn, #value, or sub for a negative one; more than 12 bits are pages (lsl #12)"""
    opcode = 0x91000000 if value >= 0 else 0xD1000000
    size = abs(value)
    pages = size >= 1 << 12
    return opcode | pages << 22 | (size >> 12 if pages else size) << 10 | base << 5 | to


def _unscaled(opcode: int, register: int, base: int, offset: int) -> int:
    return opcode | (offset & 0x1FF) << 12 | base << 5 | register


def _pair(opcode: int, first: int, second: int, base: int, offset: int) -> int:
    return opcode | (offset // 8 & 0x7F) << 15 | second << 10 | base << 5 | first


def load(register: int, base: int, offset: int = 0) -> int:
    return 0xF9400000 | offset // 8 << 10 | base << 5 | register


def store(register: int, base: int) -> int:
    return 0xF9000000 | base << 5 | register


def load_unscaled(register: int, base: int, offset: int) -> int:
    return _unscaled(0xF8400000, register, base, offset)


def store_unscaled(register: int, base: int, offset: int) -> int:
    return _unscaled(0xF8000000, register, base, offset)


def pop(register: int, size: int) -> int:
    return _unscaled(0xF8400400, register, SP, size)


def push(register: int, size: int) -> int:
    return _unscaled(0xF8000C00, register, SP, -size)


def load_pair(first: int, second: int, base: int, offset: int) -> int:
    return _pair(0xA9400000, first, second, base, offset)


def store_pair(first: int, second: int, base: int, offset: int) -> int:
    return _pair(0xA9000000, first, second, base, offset)


def pop_pair(first: int, second: int, size: int) -> int:
    return _pair(0xA8C00000, first, second, SP, size)


def push_pair(first: int, second: int, size: int) -> int:
    return _pair(0xA9800000, first, second, SP, -size)
