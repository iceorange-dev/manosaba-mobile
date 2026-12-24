"""The rewriter: a Switch module becomes an image that runs natively under Apple's or Android's kernel.

Only the instructions that cannot run there change; everything else stays byte for byte:
  x18 (the kernel's own register here), tpidr_el0, tpidrro_el0   a slot of the thread's instead, through a block in the patch area
  svc, mrs cntpct_el0                                            a call of the host, which finds the site by the return address (<name>.gates.tsv)
  mrs ctr_el0                                                    a constant, in place
  ldxr and the like                                              ldaxr, in place: these cores reorder the loads after a plain one
and the game's rules (rules.py, by build ID): CUTS replace bytes, OBS call the host at the entry of a function.

A block finds a slot through the key page, whose entries the loader fills in: Darwin's thread-specific data at tpidrro_el0, or on Android the
host's own block, whose address bionic keeps for apps at tpidr_el0 + 16. It borrows registers. On Darwin they are kept in the 128 bytes below sp,
which signals leave alone; Linux has no such zone, so there a block lowers sp first, and an instruction that uses sp is re-addressed.

Output: <name>.patched.bin (the image, the key page, the patch area at PATCH_OFF) and tables for the loader (fixups, gates) and the verifier."""
import argparse
import re
import runpy
import sys
from bisect import bisect_right
from collections import Counter
from collections.abc import Iterable
from dataclasses import dataclass, field
from enum import IntEnum, StrEnum
from itertools import combinations
from pathlib import Path
from typing import NamedTuple, assert_never

sys.path.insert(0, str(Path(__file__).resolve().parent))

import a64
import nso
import rewriter_stamp
from a64 import SP, Ins

PAGE = 0x4000
TLS_SLOT_APP = 16
TABLE_ENTRIES = 1 << 16   # a branch table's index is a halfword
MRS_TPIDR, MRS_TPIDRRO = 0xD53BD040, 0xD53BD060
MOV_X17_SP, MOV_SP_X16 = 0x910003F1, 0x9100021F
MOV_CACHE_TYPE = 0xD2A00080   # movz xN, #4, lsl #16: 64-byte data lines, at most the real size, so a loop over a range misses none
LOAD_EXCLUSIVE_MASK, LOAD_EXCLUSIVE = 0x3FC08000, 0x08400000
ACQUIRE = 0x8000
EXCLUSIVE_LOADS = ('ldxr', 'ldaxr', 'ldxp', 'ldaxp', 'ldxrb', 'ldaxrb', 'ldxrh', 'ldaxrh')
EXCLUSIVE_STORES = ('stxr', 'stlxr', 'stxp', 'stlxp', 'stxrb', 'stlxrb', 'stxrh', 'stlxrh')
LEAVES = ('b', 'bl', 'br', 'blr', 'ret', 'svc', 'brk', 'hlt', 'udf', 'clrex', a64.DATA)
HARMLESS_SYSTEM_REGISTERS = ('nzcv', 'fpcr', 'fpsr', 'dczid_el0')   # user code may use them on both sides and reads the same


class Refused(Exception):
    """Something in the module this rewriter does not handle: the product would be wrong"""


class Key(IntEnum):
    """A thread's slots, by their entry in the key page"""
    K18 = 0
    KTLS = 1
    KTLR = 2
    KGATE = 3
    KPARAM0 = 4
    KPARAM1 = 5
    KPARAM2 = 6
    KPARAM3 = 7


class Kind(StrEnum):
    X18 = 'x18'
    TLS_READ = 'tpidr_r'
    TLS_WRITE = 'tpidr_w'
    REGION_READ = 'tpidrro_r'
    COUNTER = 'cntpct'
    CACHE_TYPE = 'ctr'
    SYSTEM_CALL = 'svc'


SYSTEM_REGISTERS = {MRS_TPIDR: Kind.TLS_READ, 0xD51BD040: Kind.TLS_WRITE, MRS_TPIDRRO: Kind.REGION_READ, 0xD53BE020: Kind.COUNTER,
                    0xD53B0020: Kind.CACHE_TYPE}


class Cut(NamedTuple):
    offset: int
    old: str
    new: str
    reason: str


class Observed(NamedTuple):
    offset: int
    number: int
    word: str
    reason: str


class Gate(NamedTuple):
    returns_to: int
    kind: str
    argument: int
    site: int


@dataclass(frozen=True)
class Rules:
    cuts: list[Cut]
    observed: list[Observed]


@dataclass
class Shapes:
    """What a function does with x18 beyond single instructions"""
    windows: list[list[Ins]] = field(default_factory=list[list[Ins]])   # an exclusive load up to its store and the test of its status
    tables: dict[int, int] = field(default_factory=dict[int, int])      # br x18 into a table of branches: the table's address
    calls: dict[int, bool] = field(default_factory=dict[int, bool])     # br / blr x18 through a function pointer: does it link


def load_rules(path: Path | None, build_id: str) -> Rules:
    if path is None:
        return Rules([], [])
    rules = runpy.run_path(str(path))
    cuts: dict[str, list[tuple[int, str, str, str]]] = rules['CUTS']
    observed: dict[str, list[tuple[int, int, str, str]]] = rules['OBS']
    return Rules([Cut(*row) for row in cuts.get(build_id, [])], [Observed(*row) for row in observed.get(build_id, [])])


def names_x18(ins: Ins) -> bool:
    return 18 in ins.registers


def scratch(used: set[int]) -> tuple[int, int]:
    first, second, *_ = (register for register in range(16) if register not in used)
    return first, second


def with_x18_as(register: int, ins: Ins) -> int:
    """The instruction with another register for x18: of its register fields that hold 18, those the text calls x18"""
    want = re.sub(r'\b([xw])18\b', rf'\g<1>{register}', ins.text)
    shifts = [shift for shift in (0, 5, 10, 16) if ins.word >> shift & 31 == 18]
    for chosen in (some for count in range(len(shifts), 0, -1) for some in combinations(shifts, count)):
        word = ins.word
        for shift in chosen:
            word = word & ~(31 << shift) | register << shift
        if a64.decode_word(word, ins.address).text == want:
            return word
    raise Refused(f'{ins.address:#x} {ins.text}: no encoding without x18')


def sp_change(ins: Ins) -> int:
    """What the instruction adds to sp by pre- or post-indexing"""
    if ins.operands.startswith(('sp,', 'wsp,')):
        raise Refused(f'{ins.address:#x} {ins.text}: writes sp')
    indexed = re.search(r'\[sp, #(-?\w+)\]!|\[sp\], #(-?\w+)$', ins.operands)
    return int(indexed[1] or indexed[2], 0) if indexed else 0


def pair_on_lowered_sp(word: int, change: int) -> tuple[int, list[int]]:
    scale = 8 if word >> 30 == 2 else 4   # (ldpsw is a pair of words)
    offset = change
    lowered = 16
    match word >> 23 & 3:
        case 1:   # post-index
            offset = 0
        case 2:   # signed offset
            offset = a64.signed(word >> 15 & 0x7F, 7) * scale
            if offset < 0:
                raise Refused(f'{word:#x}: a pair below sp')
        case _:   # pre-index: the block's own pair goes below what the instruction pushes
            lowered += -change + 15 & ~15
    offset += lowered
    if offset < 64 * scale:
        return lowered, [word & ~(0x7F << 15 | 3 << 23) | offset // scale << 15 | 2 << 23]
    # past a pair's reach: its registers one by one, by ldr / str (or ldrsw) at an unsigned offset
    operation = word >> 22 & 1 and (2 if word >> 30 == 1 else 1)
    single = 0x39000000 | (3 if scale == 8 else 2) << 30 | operation << 22 | SP << 5
    return lowered, [single | (offset // scale + i) << 10 | word >> shift & 31 for i, shift in enumerate((0, 10))]


def on_lowered_sp(ins: Ins, word: int, change: int) -> tuple[int, list[int]]:
    """How far to lower sp around an instruction, and the words that then do the same; what it adds to sp is left to the block's end"""
    if not re.search(r'\bw?sp\b', ins.operands):
        return 16, [word]
    if word >> 27 & 7 == 0b101 and not word >> 26 & 1:   # a pair
        return pair_on_lowered_sp(word, change)
    size = word >> 30
    if word >> 24 & 0x3F == 0b111001 and not change:   # ldr / str, unsigned offset
        offset = (word >> 10 & 0xFFF) + (16 >> size)
        if offset <= 0xFFF:
            return 16, [word & ~(0xFFF << 10) | offset << 10]
    if word >> 24 & 0x3F == 0b111000 and not word >> 10 & 3 and not word >> 21 & 1:   # ldur / stur
        offset = a64.signed(word >> 12 & 0x1FF, 9) + 16
        if 16 <= offset <= 255:
            return 16, [word & ~(0x1FF << 12) | offset << 12]
    if word & 0xBF000000 == 0x91000000:   # add / sub xd, sp, #value
        return 16, [word, a64.add_immediate(word & 31, word & 31, 16)]
    raise Refused(f'{ins.address:#x} {ins.text}: no form on a lowered sp')


class PatchArea:
    """The blocks behind the image. Each stands for one site (or window) and jumps back behind it"""

    def __init__(self, base: int, key_page: int, *, android: bool) -> None:
        self.base, self.key_page, self.android = base, key_page, android
        self.words: list[int] = []
        self.gates: list[Gate] = []

    @property
    def here(self) -> int:
        return self.base + 4 * len(self.words)

    def emit(self, *words: int) -> None:
        self.words += words

    def jump(self, target: int) -> None:
        self.emit(a64.b(self.here, target))

    def address(self, register: int, target: int) -> None:
        self.emit(a64.adrp(register, self.here, target), a64.add_immediate(register, register, target & 0xFFF))

    def slot(self, register: int, spare: int, key: Key) -> None:
        """The address of a thread's slot"""
        if self.android:
            self.emit(MRS_TPIDR | register, a64.load(register, register, TLS_SLOT_APP))
        else:
            self.emit(MRS_TPIDRRO | register)
        self.emit(a64.adrp(spare, self.here, self.key_page), a64.load(spare, spare, 8 * key), a64.add(register, register, spare))

    def load_slot(self, register: int, spare: int, key: Key) -> None:
        self.slot(register, spare, key)
        self.emit(a64.load(register, register))

    def borrow_pair(self, first: int, second: int) -> None:
        self.emit(a64.push_pair(first, second, 16) if self.android else a64.store_pair(first, second, SP, -16))

    def return_pair(self, first: int, second: int) -> None:
        self.emit(a64.pop_pair(first, second, 16) if self.android else a64.load_pair(first, second, SP, -16))

    def borrow(self, register: int) -> None:
        self.emit(a64.push(register, 16) if self.android else a64.store_unscaled(register, SP, -16))

    def give_back(self, register: int) -> None:
        self.emit(a64.pop(register, 16) if self.android else a64.load_unscaled(register, SP, -16))

    def borrow_two(self, first: int, second: int) -> None:
        if self.android:
            self.emit(a64.push_pair(first, second, 16))
        else:
            self.emit(a64.store_unscaled(first, SP, -16), a64.store_unscaled(second, SP, -24))

    def load_x18(self, value: int, slot: int) -> None:
        self.slot(slot, value, Key.K18)
        self.emit(a64.load(value, slot))

    def plain(self, ins: Ins) -> None:
        """The value is always written back: whether an instruction writes x18 is not judged"""
        value, slot = scratch(ins.registers)
        word, change = with_x18_as(value, ins), sp_change(ins)
        if self.android:
            lowered, words = on_lowered_sp(ins, word, change)
            begin, end = a64.push_pair(value, slot, lowered), a64.pop_pair(value, slot, lowered + change)
        else:
            depth = -112 if change else -16   # deeper than what an instruction that moves sp writes
            if not -96 <= change <= 16:
                raise Refused(f'{ins.address:#x} {ins.text}: moves sp too far')
            words, begin, end = [word], a64.store_pair(value, slot, SP, depth), a64.load_pair(value, slot, SP, depth - change)
        self.emit(begin)
        self.load_x18(value, slot)
        self.emit(*words, a64.store(value, slot), end)
        self.jump(ins.address + 4)

    def conditional(self, ins: Ins) -> None:
        value, slot = scratch(ins.registers)
        self.borrow_pair(value, slot)
        self.load_x18(value, slot)
        self.emit(a64.retarget(with_x18_as(value, ins), 12))
        for target in (ins.address + 4, ins.target):
            self.return_pair(value, slot)
            self.jump(target)

    def pc_relative(self, ins: Ins) -> None:
        value, slot = scratch(set())
        self.borrow_pair(value, slot)
        self.slot(slot, value, Key.K18)
        if ins.mnemonic == 'adr':
            self.address(value, ins.target)
        else:
            self.emit(a64.adrp(value, self.here, ins.target))
        self.emit(a64.store(value, slot))
        self.return_pair(value, slot)
        self.jump(ins.address + 4)

    def table_branch(self, table: int) -> None:
        """br x18 to table + 4 i: to the i-th of as many landing pads here, each of which goes on to the original target"""
        pads = self.here + 4 * 24
        self.borrow_two(16, 17)
        self.load_slot(16, 17, Key.K18)
        self.emit(a64.load(17, SP, 8) if self.android else a64.load_unscaled(17, SP, -24))
        distance = pads - table
        sign, pages = (1 if distance > 0 else -1), abs(distance) >> 12
        while pages:
            step = min(pages, 0xFFF)
            self.emit(a64.add_immediate(16, 16, sign * step << 12))
            pages -= step
        self.emit(a64.add_immediate(16, 16, sign * (abs(distance) & 0xFFF)), 0xD61F0200)   # br x16
        self.emit(*[a64.NOP] * ((pads - self.here) // 4))
        for i in range(TABLE_ENTRIES):
            self.jump(pads + 4 * TABLE_ENTRIES + 8 * i)
        for i in range(TABLE_ENTRIES):
            self.give_back(16)
            self.jump(table + 4 * i)

    def pointer_branch(self, ins: Ins, *, links: bool) -> None:
        """br / blr through a function pointer: x17 may be lost at any call, so it carries the target; x30 is the site's, as unwinding expects"""
        self.borrow(16)
        self.load_slot(17, 16, Key.K18)
        self.give_back(16)
        if links:
            self.address(30, ins.address + 4)
        self.emit(0xD61F0220)   # br x17

    def stack_allocation(self, ins: Ins) -> None:
        """mov sp, x18, the new and lower sp: what was kept below the old one is then inside the allocation, reached through x17"""
        kept = (0, 8) if self.android else (-16, -24)
        self.borrow_two(16, 17)
        self.load_slot(16, 17, Key.K18)
        self.emit(MOV_X17_SP, MOV_SP_X16)
        self.emit(*(a64.load(to, 17, at) if at >= 0 else a64.load_unscaled(to, 17, at) for to, at in zip((16, 17), kept, strict=True)))
        self.jump(ins.address + 4)

    def read_slot(self, ins: Ins, key: Key) -> None:
        register = ins.word & 31
        spare = 16 if register != 16 else 17
        self.borrow(spare)
        self.load_slot(register, spare, key)
        self.give_back(spare)
        self.jump(ins.address + 4)

    def write_slot(self, ins: Ins, key: Key) -> None:
        register = ins.word & 31
        slot = next(r for r in range(16) if r != register)
        spare = next(r for r in (16, 17) if r != register)
        self.borrow_two(slot, spare)
        self.slot(slot, spare, key)
        self.emit(a64.store(register, slot))
        if self.android:
            self.emit(a64.pop_pair(slot, spare, 16))
        else:
            self.emit(a64.load_unscaled(spare, SP, -24), a64.load_unscaled(slot, SP, -16))
        self.jump(ins.address + 4)

    def gate(self, site: int, kind: str, argument: int, then: Iterable[int] = ()) -> None:
        """A call of the host; x29 is the guest's own again before it, as the host may walk the frames"""
        self.emit(a64.push_pair(29, 30, 16))
        self.load_slot(30, 29, Key.KGATE)
        self.emit(a64.load(29, SP), 0xD63F03C0)   # blr x30
        self.gates.append(Gate(self.here, kind, argument, site))
        self.emit(a64.pop_pair(29, 30, 16), *then)
        self.jump(site + 4)

    def window(self, code: list[Ins]) -> None:
        """An exclusive section copied whole: a slot access between its load and its store could keep the store from ever succeeding"""
        first, end = code[0].address, code[-1].address + 4
        value, slot = scratch(set[int]().union(*(ins.registers for ins in code)))
        if any('sp' in ins.operands or ins.is_pc_relative for ins in code):
            raise Refused(f'{first:#x}: an exclusive section that depends on where it runs')
        self.borrow_pair(value, slot)
        self.load_x18(value, slot)
        copy = self.here
        exits = [end]   # falling out of the copy's end comes first
        for ins in code:
            word = with_x18_as(value, ins) if names_x18(ins) else ins.word
            if ins.is_branch:
                inside = first <= ins.target < end
                if not inside:
                    exits.append(ins.target)
                to = copy + ins.target - first if inside else copy + end - first + 16 * (len(exits) - 1)
                word = a64.retarget(word, to - self.here)
            self.emit(word)
        for target in exits:
            self.emit(a64.store(value, slot))
            self.return_pair(value, slot)
            self.jump(target)
            self.emit(a64.NOP)


def exclusive_sections(code: list[Ins]) -> list[list[Ins]]:
    """Each exclusive load up to its store, with the cbz / cbnz on the store's status"""
    found: list[list[Ins]] = []
    for i, first in enumerate(code):
        if first.mnemonic not in EXCLUSIVE_LOADS:
            continue
        j = i + 1
        while j < len(code) and code[j].mnemonic not in (*LEAVES, *EXCLUSIVE_LOADS, *EXCLUSIVE_STORES):
            j += 1
        if j < len(code) and code[j].mnemonic in EXCLUSIVE_STORES:
            status = code[j].operands.split(',')[0]
            tested = j + 1 < len(code) and code[j + 1].mnemonic in ('cbz', 'cbnz') and code[j + 1].operands.split(',')[0] == status
            found.append(code[i:j + 1 + tested])
    return found


def last_x18_write(before: list[Ins]) -> int | None:
    """The index of the instruction in the same straight run that set x18 last"""
    for i in range(len(before) - 1, -1, -1):
        ins = before[i]
        if ins.is_branch or ins.mnemonic in LEAVES:
            return None
        if ins.operands.startswith(('x18,', 'w18,')) and not ins.mnemonic.startswith(('st', 'cmp', 'cmn', 'tst')):
            return i
    return None


def branch_table(before: list[Ins]) -> int | None:
    """The table of `ldrh wN, [...]; adr x18, table; add x18, x18, xN, lsl #2; br x18`"""
    at = last_x18_write(before)
    index = re.fullmatch(r'add x18, x18, x(\d+), lsl #2', before[at].text) if at is not None else None
    base = last_x18_write(before[:at]) if index else None
    if index is None or base is None or before[base].mnemonic != 'adr':
        return None
    halfword = any(ins.text.startswith(f'ldrh w{index[1]}, ') for ins in before[-8:])
    return before[base].target if halfword else None


def is_stack_allocation(before: list[Ins]) -> bool:
    """x18 = (a copy of sp) - a size, just before mov sp, x18: sp only goes down"""
    at = last_x18_write(before)
    taken = re.fullmatch(r'sub x18, (x\d+), x\d+', before[at].text) if at is not None else None
    if not taken or at is None:
        return False
    source = next((ins for ins in reversed(before[:at]) if ins.is_branch or ins.mnemonic in LEAVES or ins.operands.startswith(f'{taken[1]},')), None)
    return source is not None and source.text == f'mov {taken[1]}, sp'


def shapes_of(code: list[Ins]) -> Shapes:
    shapes = Shapes()
    for i, ins in enumerate(code):
        if ins.text in ('br x18', 'blr x18'):
            table = branch_table(code[:i]) if ins.mnemonic == 'br' else None
            write = last_x18_write(code[:i])
            if table is not None:
                shapes.tables[ins.address] = table
            elif ins.mnemonic == 'blr' or write is not None and code[write].text.startswith('ldr x18, ['):
                shapes.calls[ins.address] = ins.mnemonic == 'blr'
            else:
                raise Refused(f'{ins.address:#x} {ins.text}: neither a branch table nor a function pointer')
        elif ins.text == 'mov sp, x18' and not is_stack_allocation(code[max(0, i - 16):i]):
            raise Refused(f'{ins.address:#x} {ins.text}: not a stack allocation')
    shapes.windows = [section for section in exclusive_sections(code) if any(map(names_x18, section))]
    for section in shapes.windows:
        first, last = section[0].address, section[-1].address
        for ins in code:
            if ins.is_branch and first < ins.target <= last and not first <= ins.address <= last:
                raise Refused(f'{ins.address:#x} branches into the exclusive section at {first:#x}')
    return shapes


class Rewriter:
    def __init__(self, module: nso.Module, rules: Rules, *, android: bool) -> None:
        self.module, self.rules = module, rules
        self.image = bytearray(module.image)
        self.key_page = len(self.image) + PAGE - 1 & ~(PAGE - 1)
        self.image += bytes(self.key_page + PAGE - len(self.image))
        self.area = PatchArea(len(self.image) + 0xFFFF & ~0xFFFF, self.key_page, android=android)
        self.starts = nso.function_starts(module)
        self.kinds: dict[int, Kind] = {}
        self.acquired: dict[int, int] = {}
        self.shapes = Shapes()

    def cut(self) -> set[int]:
        """The rules' cuts; the words they cover"""
        words: set[int] = set()
        for cut in self.rules.cuts:
            old, new = bytes.fromhex(cut.old), bytes.fromhex(cut.new)
            if len(old) != len(new) or bytes(self.image[cut.offset:cut.offset + len(old)]) != old:
                raise Refused(f'cut {cut.offset:#x}: the original bytes differ')
            self.image[cut.offset:cut.offset + len(new)] = new
            words.update(range(cut.offset & ~3, cut.offset + len(old), 4))
        return words

    def find_sites(self, cut_words: set[int]) -> None:
        with memoryview(self.image)[:self.module.text_end] as text, text.cast('I') as words:
            for i, word in enumerate(words):
                if word & LOAD_EXCLUSIVE_MASK == LOAD_EXCLUSIVE and 4 * i not in cut_words and a64.decode_word(word).mnemonic.startswith('ldx'):
                    self.acquired[4 * i] = word
                    words[i] = word = word | ACQUIRE
                if word & 0xFFE0001F == 0xD4000001:
                    self.kinds[4 * i] = Kind.SYSTEM_CALL
                elif word & 0xFFD00000 == 0xD5100000:
                    if kind := system_register(word, 4 * i):
                        self.kinds[4 * i] = kind
                elif 18 in (word & 31, word >> 5 & 31, word >> 10 & 31, word >> 16 & 31) and names_x18(a64.decode_word(word, 4 * i)):
                    self.kinds[4 * i] = Kind.X18

    def find_shapes(self) -> None:
        ends = [*self.starts[1:], self.module.text_end]
        functions = {bisect_right(self.starts, site) - 1 for site, kind in self.kinds.items() if kind is Kind.X18}
        for i in sorted(functions):
            found = shapes_of(a64.decode(self.image[self.starts[i]:ends[i]], self.starts[i]))
            self.shapes.windows += found.windows
            self.shapes.tables |= found.tables
            self.shapes.calls |= found.calls

    def put(self, site: int, word: int) -> None:
        self.image[site:site + 4] = word.to_bytes(4, 'little')

    def rewrite_x18(self, ins: Ins) -> None:
        match ins.mnemonic:
            case 'br' if ins.address in self.shapes.tables:
                self.area.table_branch(self.shapes.tables[ins.address])
            case 'br' | 'blr':
                self.area.pointer_branch(ins, links=self.shapes.calls[ins.address])
            case 'cbz' | 'cbnz' | 'tbz' | 'tbnz':
                self.area.conditional(ins)
            case 'adr' | 'adrp':
                self.area.pc_relative(ins)
            case 'mov' if ins.operands == 'sp, x18':
                self.area.stack_allocation(ins)
            case _ if ins.is_pc_relative or ins.mnemonic in ('ret', *EXCLUSIVE_STORES):   # (a store's section was not found)
                raise Refused(f'{ins.address:#x} {ins.text}: cannot run in a block')
            case _:
                self.area.plain(ins)

    def rewrite(self, ins: Ins, kind: Kind) -> None:
        match kind:
            case Kind.X18:
                self.rewrite_x18(ins)
            case Kind.TLS_READ:
                self.area.read_slot(ins, Key.KTLS)
            case Kind.REGION_READ:
                self.area.read_slot(ins, Key.KTLR)
            case Kind.TLS_WRITE:
                self.area.write_slot(ins, Key.KTLS)
            case Kind.SYSTEM_CALL:
                self.area.gate(ins.address, kind, ins.word >> 5 & 0xFFFF)
            case Kind.COUNTER:
                self.area.gate(ins.address, kind, ins.word & 31)
            case Kind.CACHE_TYPE:
                pass   # in place (run)
            case _:
                assert_never(kind)

    def observe(self, rule: Observed) -> None:
        """A call of the host before a function's first instruction, which then runs in the patch area"""
        ins = a64.decode_word(nso.u32(self.image, rule.offset), rule.offset)
        movable = not (ins.is_branch or ins.is_pc_relative or ins.mnemonic in LEAVES)
        if f'{ins.word:08x}' != rule.word or rule.offset not in self.starts or rule.offset in self.kinds or not movable:
            raise Refused(f'observed function {rule.offset:#x}: {ins.text} is not the instruction of the rule, or cannot move')
        start = self.area.here
        self.area.gate(rule.offset, 'obs', rule.number, [ins.word])
        self.put(rule.offset, a64.b(rule.offset, start))

    def run(self) -> None:
        self.find_sites(self.cut())
        self.find_shapes()
        for window in self.shapes.windows:
            start = self.area.here
            self.area.window(window)
            self.put(window[0].address, a64.b(window[0].address, start))
            for ins in window:
                self.kinds.pop(ins.address, None)
        for site, kind in sorted(self.kinds.items()):
            ins = a64.decode_word(nso.u32(self.image, site), site)
            start = self.area.here
            self.rewrite(ins, kind)
            self.put(site, MOV_CACHE_TYPE | ins.word & 31 if kind is Kind.CACHE_TYPE else a64.b(site, start))
        for rule in self.rules.observed:
            self.observe(rule)

    def product(self) -> bytes:
        return bytes(self.image) + bytes(self.area.base - len(self.image)) + b''.join(word.to_bytes(4, 'little') for word in self.area.words)

    def tables(self, stamp: str) -> dict[str, Iterable[str]]:
        module, area, shapes = self.module, self.area, self.shapes
        build = f'# BUILD_ID\t{module.build_id}'
        layout = {'PATCH_OFF': area.base, 'KEY_PAGE_OFF': self.key_page, 'KEY_PAGE_SIZE': PAGE, 'TEXT_END': module.text_end, 'RO_OFF': module.rodata,
                  'DATA_OFF': module.data}
        return {
            'fixups': [*(f'# {name}\t{value:#x}' for name, value in layout.items()), *(['# TARGET_ANDROID\t1'] if area.android else []),
                       *(f'# KEY_{key.name}_IDX\t{key}' for key in Key), f'# REWRITER\t0x{stamp}'],
            'gates': [f'{gate.returns_to:#x}\t{gate.kind}\t{gate.argument}\t{gate.site:#x}' for gate in area.gates],
            'sites': [*(f'{site:#x}\t{kind}' for site, kind in sorted(self.kinds.items())),
                      *(f'{window[0].address:#x}\tW\t{window[-1].address + 4:#x}' for window in shapes.windows),
                      *(f'{site:#x}\tJ\t{table:#x}\t{TABLE_ENTRIES}' for site, table in shapes.tables.items()),
                      *(f'{site:#x}\tT\t{links:d}' for site, links in sorted(shapes.calls.items()))],
            'acq': [build, *(f'{site:#x}\t{word:08x}' for site, word in self.acquired.items())],
            'cuts': [build, *(f'{cut.offset:#x}\t{cut.old}\t{cut.new}\t{cut.reason}' for cut in self.rules.cuts)],
            'obs': [build, *(f'{rule.offset:#x}\t{rule.number}\t{rule.word}\t{rule.reason}' for rule in self.rules.observed)],
        }


def system_register(word: int, address: int) -> Kind | None:
    """What an mrs / msr becomes; None for a register that is the same here"""
    if kind := SYSTEM_REGISTERS.get(word & ~31):
        return kind
    ins = a64.decode_word(word, address)
    if not any(name in HARMLESS_SYSTEM_REGISTERS for name in ins.operands.split(', ')):
        raise Refused(f'{address:#x} {ins.text}: a system register that traps here or reads another value')
    return None


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('module', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('name')
    parser.add_argument('--rules', type=Path)
    parser.add_argument('--target', choices=('apple', 'android'), default='apple')
    options = parser.parse_args()
    module = nso.load(options.module)
    rewriter = Rewriter(module, load_rules(options.rules, module.build_id), android=options.target == 'android')
    rewriter.run()
    options.output.mkdir(parents=True, exist_ok=True)
    (options.output / f'{options.name}.patched.bin').write_bytes(rewriter.product())
    for name, lines in rewriter.tables(rewriter_stamp.stamp(options.rules)).items():
        (options.output / f'{options.name}.{name}.tsv').write_text(''.join(f'{line}\n' for line in lines))
    counts = Counter(rewriter.kinds.values())
    print(f'{options.name}: {len(rewriter.shapes.windows)} exclusive sections, {len(rewriter.acquired)} acquire loads, '
          f'{", ".join(f"{count} {kind}" for kind, count in counts.items())}, {4 * len(rewriter.area.words)} bytes of blocks')


if __name__ == '__main__':
    main()
