"""Compares whole functions: fnfuzz.py <product folder> <module> <NSO> [--seed N] [--jobs N]

Every function with a rewritten site runs in the original and in the rewritten image from the same random registers, heap and arguments, until it
returns, calls an import or the host, faults or runs too long. Both must end alike and leave the same registers and memory. Functions no trial got to
such an end in are counted, not failed. Last line: FNFUZZ <module> OK | FAIL; exit code 0 / 1."""
import argparse
import multiprocessing
import os
import random
import struct
import sys
from bisect import bisect_right
from collections import Counter
from collections.abc import Callable
from dataclasses import dataclass, replace
from functools import cache
from pathlib import Path

sys.path.extend(str(Path(__file__).resolve().parent.parent / folder) for folder in ('tools', 'verify'))

import nso
from emulator import (
    ENTRY_SP,
    GATE,
    HEAP_SIZE,
    IMAGE,
    IMPORTS,
    RETURN,
    STACK,
    STACK_SIZE,
    Fault,
    HostCall,
    Imported,
    Machine,
    OutOfSteps,
    Registers,
    Returned,
    memory_difference,
    register_difference,
)
from product import Product, load

TRIALS, STEPS, CHUNKS = 6, 200_000, 64


@dataclass(frozen=True)
class Outcome:
    function: int
    endings: list[str]
    differences: list[str]


@dataclass(frozen=True)
class Job:
    product: Product
    imports: list[str]
    images: tuple[bytes, bytes]   # original, rewritten: relocated alike
    functions: list[int]
    heap: bytes
    seed: int


def relocated(product: Product) -> tuple[list[str], tuple[bytes, bytes]]:
    """The names of the imports, each at 16 bytes of its own from IMPORTS on, and both images with their relocations applied"""
    original, rewritten = bytearray(product.expected), bytearray(product.image)
    for site, kind in product.sites.items():
        if kind == 'ctr':   # a constant now, on purpose
            original[site:site + 4] = rewritten[site:site + 4]
    imports: dict[str, int] = {}
    for offset, kind, symbol, addend in nso.relocations(product.original.image):
        if kind == nso.RELATIVE or symbol is None:
            value = IMAGE + addend
        else:
            address = IMAGE + symbol.address if symbol.defined else IMPORTS + 16 * imports.setdefault(symbol.name, len(imports))
            value = address + (addend if kind == nso.ABSOLUTE else 0)
        for image in (original, rewritten):
            struct.pack_into('<Q', image, offset, value & 2 ** 64 - 1)
    return list(imports), (bytes(original), bytes(rewritten))


def value(rng: random.Random) -> int:
    chance = rng.random()
    if chance < 0.4:
        return rng.randrange(HEAP_SIZE) & ~7
    return rng.getrandbits(8 if chance < 0.7 else 32 if chance < 0.85 else 64)


def registers(rng: random.Random) -> Registers:
    general = [value(rng) for _ in range(30)]
    thread, region = (rng.randrange(HEAP_SIZE) & ~15 for _ in range(2))
    return Registers((*general, RETURN), tuple(rng.getrandbits(128) for _ in range(32)), ENTRY_SP, rng.randrange(16) << 28, thread, region)


class Sides:
    def __init__(self, job: Job) -> None:
        self.job = job
        self.original, self.rewritten = (Machine(job.product, image, job.heap, rewritten=i == 1) for i, image in enumerate(job.images))
        for side in (self.original, self.rewritten):
            side.stop_at(IMPORTS, 16 * len(job.imports) + 1, lambda address: Imported(job.imports[(address - IMPORTS) // 16]))
            side.stop_at(RETURN, 4, lambda _: Returned())
        for site, kind in job.product.sites.items():
            if kind in ('svc', 'cntpct'):
                self.original.stop_at(IMAGE + site, 4, lambda address: HostCall(address - IMAGE))
        self.rewritten.stop_at(GATE, 4, lambda _: HostCall(self.calling_site()))

    def calling_site(self) -> int:
        """Which site called the host, by the address it returns to; -1 for an address spoilt by a function let loose on random pointers"""
        _, _, site = self.job.product.gates.get(self.rewritten.registers().general[30] - IMAGE, ('', 0, -1))
        return site

    def trial(self, function: int, rng: random.Random) -> tuple[str, str]:
        """How it ended, and what differed"""
        start = registers(rng)
        arguments = b''.join(struct.pack('<Q', value(rng)) for _ in range(64))
        ending, other = self.original.run(function, start, STEPS, arguments), self.rewritten.run(function, start, 4 * STEPS, arguments)
        before, after = self.original.registers(), self.rewritten.registers()
        if isinstance(ending, OutOfSteps) or isinstance(other, OutOfSteps):
            return 'too long', ''
        if not all(STACK <= side.sp <= STACK + STACK_SIZE for side in (before, after)):
            return 'stack left', ''   # an allocation of a random size
        if ending != other:
            return 'different', f'{ending} but {other}'
        if isinstance(ending, Fault):
            return 'fault', ''
        if isinstance(ending, HostCall):   # inside the block, which has saved x29 and x30
            general = (*after.general[:30], before.general[30])
            after = replace(after, sp=after.sp + 16, general=general)
        return type(ending).__name__, ', '.join(register_difference(before, after) + memory_difference(self.original, self.rewritten, before.sp))


JOBS: list[Job] = []   # what the forked workers take their part of


@cache
def sides_of(index: int) -> Sides:
    return Sides(JOBS[index])


def work(part: int) -> list[Outcome]:
    job, sides = JOBS[0], sides_of(0)
    found: list[Outcome] = []
    for function in job.functions[part::CHUNKS]:
        rng = random.Random(f'{job.seed} {function}')
        trials = [sides.trial(function, rng) for _ in range(TRIALS)]
        found.append(Outcome(function, [ending for ending, _ in trials], [difference for _, difference in trials if difference]))
    return found


def heap_of(rng: random.Random) -> bytes:
    """Half the words of the heap point back into it; the same 512 KiB again and again"""
    kinds: list[Callable[[], int]] = [lambda: rng.getrandbits(24) & ~7, lambda: rng.getrandbits(rng.choice((8, 32, 64)))]
    return struct.pack('<65536Q', *(kinds[rng.getrandbits(1)]() for _ in range(65536))) * (HEAP_SIZE >> 19)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', type=Path)
    parser.add_argument('name')
    parser.add_argument('module', type=Path)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    options = parser.parse_args()
    product = load(options.folder, options.name, options.module)
    starts = nso.function_starts(product.original)
    functions = sorted({starts[bisect_right(starts, site) - 1] for site in [*product.sites, *product.windows]})
    JOBS.append(Job(product, *relocated(product), functions, heap_of(random.Random(options.seed)), options.seed))
    with multiprocessing.get_context('fork').Pool(options.jobs) as pool:
        outcomes = sorted((outcome for part in pool.imap_unordered(work, range(CHUNKS)) for outcome in part), key=lambda outcome: outcome.function)
    different = [outcome for outcome in outcomes if outcome.differences]
    for outcome in different[:30]:
        print(f'DIFF {outcome.function:#x}: {outcome.differences[0]}')
    endings = Counter(ending for outcome in outcomes for ending in outcome.endings)
    ended = sum(bool({'Returned', 'Imported', 'HostCall'} & {*outcome.endings}) for outcome in outcomes)
    print(f'FNFUZZ {product.name} {"FAIL" if different else "OK"} functions={len(outcomes)} ran_to_an_end={ended} different={len(different)} '
          f'trials: {", ".join(f"{count} {ending}" for ending, count in endings.most_common())}')
    return 1 if different else 0


if __name__ == '__main__':
    sys.exit(main())
