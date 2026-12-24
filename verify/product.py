"""A rewritten module as the checks read it: its image, its tables and the original it was made from."""
import re
import sys
from dataclasses import dataclass
from functools import cached_property
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))

import a64
import nso
from a64 import Ins

ACQUIRE = 0x8000
KEYS = ('K18', 'KTLS', 'KTLR', 'KGATE')


def rows(path: Path) -> list[list[str]]:
    return [line.split('\t') for line in path.read_text().splitlines() if not line.startswith('#')]


@dataclass(frozen=True)
class Product:
    name: str
    image: bytes
    original: nso.Module
    header: dict[str, str]
    sites: dict[int, str]                # one rewritten instruction: its kind
    windows: dict[int, int]              # an exclusive section moved whole: its end
    tables: dict[int, tuple[int, int]]   # br x18 into a table of branches: its address and number of entries
    calls: set[int]                      # br / blr x18 through a function pointer
    acquired: dict[int, int]             # load-exclusives made acquire loads: the original word
    cuts: dict[int, bytes]
    observed: dict[int, int]             # functions that call the host first: the number of the call
    gates: dict[int, tuple[str, int, int]]   # the address a host call returns to: kind, argument, site

    @cached_property
    def android(self) -> bool:
        return 'TARGET_ANDROID' in self.header

    def offset(self, name: str) -> int:
        return int(self.header[name], 0)

    @cached_property
    def patch_off(self) -> int:
        return self.offset('PATCH_OFF')

    def block(self, site: int) -> int:
        """Where the branch at a site goes: its block"""
        target = a64.branch_target(nso.u32(self.image, site), site)
        if target is None or not self.patch_off <= target < len(self.image):
            raise ValueError(f'{site:#x} is no branch into the patch area')
        return target

    def code(self, address: int, count: int) -> list[Ins]:
        return a64.decode(self.image[address:address + 4 * count], address)

    def slot_text(self, register: int, spare: int, key: str) -> list[str]:
        """The instructions that put the address of a thread's slot in a register"""
        index = 8 * int(self.header[f'KEY_{key}_IDX'])
        entry = f'[x{spare}, #{index:#x}]' if index > 9 else f'[x{spare}, #{index}]' if index else f'[x{spare}]'
        base = [f'mrs x{register}, tpidr_el0', f'ldr x{register}, [x{register}, #0x10]'] if self.android else [f'mrs x{register}, tpidrro_el0']
        return [*base, f'adrp x{spare}, #{self.offset("KEY_PAGE_OFF"):#x}', f'ldr x{spare}, {entry}', f'add x{register}, x{register}, x{spare}']

    @cached_property
    def expected(self) -> bytes:
        """The original with the acquire loads and the cuts: what the product is but for its sites and blocks"""
        image = bytearray(self.original.image)
        for site, word in self.acquired.items():
            image[site:site + 4] = (word | ACQUIRE).to_bytes(4, 'little')
        for offset, new in self.cuts.items():
            image[offset:offset + len(new)] = new
        return bytes(image) + bytes(self.patch_off - len(image))


def load(folder: Path, name: str, module: Path) -> Product:
    def table(kind: str) -> list[list[str]]:
        return rows(folder / f'{name}.{kind}.tsv')

    original = nso.load(module)
    text = (folder / f'{name}.fixups.tsv').read_text()
    if original.build_id not in (folder / f'{name}.cuts.tsv').read_text().splitlines()[0]:
        raise ValueError(f'{folder} was made from another {name}')
    sites, more = table('sites'), {'W', 'J', 'T'}
    return Product(
        name, (folder / f'{name}.patched.bin').read_bytes(), original,
        dict(re.findall(r'# (\w+)\t(\w+)', text)),
        {int(row[0], 16): row[1] for row in sites if row[1] not in more},
        {int(row[0], 16): int(row[2], 16) for row in sites if row[1] == 'W'},
        {int(row[0], 16): (int(row[2], 16), int(row[3])) for row in sites if row[1] == 'J'},
        {int(row[0], 16) for row in sites if row[1] == 'T'},
        {int(row[0], 16): int(row[1], 16) for row in table('acq')},
        {int(row[0], 16): bytes.fromhex(row[2]) for row in table('cuts')},
        {int(row[0], 16): int(row[1]) for row in table('obs')},
        {int(row[0], 16): (row[1], int(row[2]), int(row[3], 16)) for row in table('gates')})
