"""One side of a comparison in Unicorn: the original or the rewritten image, with the same registers and memory around it."""
# pyright: standard, reportMissingImports=false
# (Unicorn has no type information: this module is its boundary)
import struct
from collections.abc import Callable
from contextlib import suppress
from dataclasses import dataclass

import unicorn as uc
import unicorn.arm64_const as arm
from unicorn import Uc, UcError

from product import KEYS, Product

HEAP_SIZE = 0x100_0000   # at 0, so that a small number is an address too
STACK, STACK_SIZE = 0x2000_0000, 0x10_0000
ENTRY_SP = STACK + STACK_SIZE - 0x1_0000   # a caller's arguments lie above
SLOTS, TLS = 0x3000_0000, 0x3100_0000
IMAGE = 0x1_0000_0000
IMPORTS, RETURN, GATE, NOWHERE = 0x3_0000_0000, 0x4_0000_0000, 0x5_0000_0000, 0xF_0000_0000
SLOT = {key: 0x960 + 8 * i for i, key in enumerate(KEYS)}
SIGNAL_FRAME = bytes([0xA5]) * 256
GENERAL = [getattr(arm, f'UC_ARM64_REG_X{i}') for i in range(31)]
VECTORS = [getattr(arm, f'UC_ARM64_REG_Q{i}') for i in range(32)]


@dataclass(frozen=True)
class Registers:
    general: tuple[int, ...]
    vectors: tuple[int, ...]
    sp: int
    flags: int
    thread: int   # tpidr_el0
    region: int   # tpidrro_el0


@dataclass(frozen=True)
class Fault:
    address: int


@dataclass(frozen=True)
class OutOfSteps:
    pass


@dataclass(frozen=True)
class Left:
    """The code under test was left for this offset of the image"""
    offset: int


@dataclass(frozen=True)
class Returned:
    pass


@dataclass(frozen=True)
class Imported:
    name: str


@dataclass(frozen=True)
class HostCall:
    site: int


Ending = Fault | OutOfSteps | Left | Returned | Imported | HostCall


class Machine:
    def __init__(self, product: Product, image: bytes, heap: bytes, *, rewritten: bool) -> None:
        self.product, self.image, self.heap, self.rewritten = product, image, heap, rewritten
        self.written: list[tuple[int, int]] = []
        self.poisoned: list[tuple[int, int]] = []
        self.ending: Ending | None = None
        self.core = Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        data = uc.UC_PROT_READ | uc.UC_PROT_WRITE
        for address, size in ((0, HEAP_SIZE), (STACK, STACK_SIZE), (SLOTS, 0x1000), (TLS, 0x1000)):
            self.core.mem_map(address, size, data)
        for address in (IMPORTS, RETURN, GATE):
            self.core.mem_map(address, 0x10_0000, uc.UC_PROT_READ | uc.UC_PROT_EXEC)
        base = product.patch_off
        self.end = IMAGE + (len(product.image) + 0xFFFF & ~0xFFFF)
        self.core.mem_map(IMAGE, base, data | uc.UC_PROT_EXEC)
        self.core.mem_map(IMAGE + base, self.end - IMAGE - base, uc.UC_PROT_EXEC)   # the same on both sides: no data there
        self.core.mem_write(0, heap)
        self.core.mem_write(IMAGE, image)
        self.core.mem_write(TLS + 16, struct.pack('<Q', SLOTS))
        self.core.hook_add(uc.UC_HOOK_MEM_WRITE, self._write)
        self.core.hook_add(uc.UC_HOOK_MEM_INVALID, self._fault)

    def _write(self, _core: Uc, _access: int, address: int, size: int, _value: int, _data: object) -> None:
        self.written.append((address, size))

    def _fault(self, _core: Uc, _access: int, address: int, _size: int, _value: int, _data: object) -> bool:
        self.ending = Fault(address)
        return False

    def stop_at(self, begin: int, size: int, ending: Callable[[int], Ending | None]) -> None:
        """Asks before each instruction of a range whether the run ends there"""
        def reached(core: Uc, address: int, _size: int, _data: object) -> None:
            self.ending = ending(address)
            if self.ending is not None:
                core.emu_stop()
        self.core.hook_add(uc.UC_HOOK_CODE, reached, begin=begin, end=begin + size - 1)

    def deliver_signals(self) -> None:
        """Before each instruction of a block, what a signal does: it writes its frame below sp, beyond the 128 bytes Darwin leaves alone"""
        zone = 0 if self.product.android else 128

        def signal(core: Uc, _address: int, _size: int, _data: object) -> None:
            frame = core.reg_read(arm.UC_ARM64_REG_SP) - zone - len(SIGNAL_FRAME)
            if STACK <= frame < STACK + STACK_SIZE:
                core.mem_write(frame, SIGNAL_FRAME)
                self.poisoned.append((frame, len(SIGNAL_FRAME)))
        self.core.hook_add(uc.UC_HOOK_CODE, signal, begin=IMAGE + self.product.patch_off, end=self.end - 1)

    def put_code(self, offset: int, word: int) -> None:
        self.core.mem_write(IMAGE + offset, word.to_bytes(4, 'little'))
        self.core.ctl_remove_cache(IMAGE + offset, IMAGE + offset + 4)

    def _initial(self, address: int, size: int) -> bytes:
        if address < HEAP_SIZE:
            return self.heap[address:address + size]
        if IMAGE <= address < IMAGE + len(self.image):
            return self.image[address - IMAGE:address - IMAGE + size]
        return bytes(size)

    def _reset(self) -> None:
        for address, size in self.written + self.poisoned:
            with suppress(UcError):   # (a write that faulted is recorded too)
                self.core.mem_write(address, self._initial(address, size))
        self.written.clear()
        self.poisoned.clear()
        self.ending = None

    def _set(self, registers: Registers) -> None:
        values = dict(zip(GENERAL + VECTORS, registers.general + registers.vectors, strict=True))
        values |= {arm.UC_ARM64_REG_SP: registers.sp, arm.UC_ARM64_REG_NZCV: registers.flags, arm.UC_ARM64_REG_FPCR: 0, arm.UC_ARM64_REG_FPSR: 0,
                   arm.UC_ARM64_REG_TPIDR_EL0: registers.thread, arm.UC_ARM64_REG_TPIDRRO_EL0: registers.region}
        if self.rewritten:
            values |= {arm.UC_ARM64_REG_X18: 0xDEADBEEF_DEADBEEF, arm.UC_ARM64_REG_TPIDR_EL0: TLS if self.product.android else 0,
                       arm.UC_ARM64_REG_TPIDRRO_EL0: 0 if self.product.android else SLOTS}
            slots = {'K18': registers.general[18], 'KTLS': registers.thread, 'KTLR': registers.region, 'KGATE': GATE}
            for key, value in slots.items():
                self.core.mem_write(SLOTS + SLOT[key], struct.pack('<Q', value))
                entry = IMAGE + self.product.offset('KEY_PAGE_OFF') + 8 * self.product.offset(f'KEY_{key}_IDX')
                self.core.mem_write(entry, struct.pack('<Q', SLOT[key]))
        for register, value in values.items():
            self.core.reg_write(register, value)

    def run(self, start: int, registers: Registers, limit: int, arguments: bytes = b'') -> Ending:
        self._reset()
        self._set(registers)
        self.core.mem_write(ENTRY_SP, arguments)
        with suppress(UcError):   # (a fault is in self.ending)
            self.core.emu_start(IMAGE + start, NOWHERE, count=limit)
        return self.ending or OutOfSteps()

    def _slot(self, key: str) -> int:
        return int.from_bytes(self.core.mem_read(SLOTS + SLOT[key], 8), 'little')

    def registers(self) -> Registers:
        """The registers now, as the original program sees them"""
        general, vectors = ([self.core.reg_read(register) for register in names] for names in (GENERAL, VECTORS))
        thread, region = self.core.reg_read(arm.UC_ARM64_REG_TPIDR_EL0), self.core.reg_read(arm.UC_ARM64_REG_TPIDRRO_EL0)
        if self.rewritten:
            general[18], thread, region = self._slot('K18'), self._slot('KTLS'), self._slot('KTLR')
        sp, flags = self.core.reg_read(arm.UC_ARM64_REG_SP), self.core.reg_read(arm.UC_ARM64_REG_NZCV)
        return Registers(tuple(general), tuple(vectors), sp, flags, thread, region)

    def written_bytes(self) -> set[int]:
        return {at for address, size in self.written for at in range(address, address + size)}

    def byte(self, address: int) -> int:
        return self.core.mem_read(address, 1)[0]


def register_difference(before: Registers, after: Registers) -> list[str]:
    names = [f'x{i}' for i, pair in enumerate(zip(before.general, after.general, strict=True)) if pair[0] != pair[1]]
    names += [f'v{i}' for i, pair in enumerate(zip(before.vectors, after.vectors, strict=True)) if pair[0] != pair[1]]
    return names + [name for name in ('sp', 'flags', 'thread', 'region') if getattr(before, name) != getattr(after, name)]


def memory_difference(original: Machine, rewritten: Machine, sp: int) -> list[str]:
    """A byte either side wrote that differs. Below sp the stack is dead; what only a block wrote below the entry's sp are registers it borrowed"""
    ours, theirs = original.written_bytes(), rewritten.written_bytes()
    slots = {at for at in theirs if SLOTS <= at < SLOTS + 0x1000}
    if slots - {SLOTS + SLOT[key] + i for key in ('K18', 'KTLS') for i in range(8)}:
        return ['another slot']
    compared = {at for at in ours | theirs - slots if not STACK <= at < sp and (at in ours or not STACK <= at < ENTRY_SP)}
    return [f'memory at {at:#x}' for at in sorted(compared) if original.byte(at) != rewritten.byte(at)][:1]
