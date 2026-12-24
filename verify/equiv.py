"""Compares every rewritten site with the instruction it replaced: equiv.py <product folder> <module> <NSO> [--seed N] [--jobs N]

The original instruction and the block run in Unicorn from the same random registers and memory, with a signal delivered before each of the block's
instructions; registers, flags, memory written, the address reached and faults must agree. A site needs two trials that do not fault. A conditional
branch goes both ways: at a site by the values of x18, inside an exclusive section by force, in both copies. So that a passing run means something,
some blocks are then broken on purpose, and every one must be found.
Calls of the host and cache type reads are the host's meaning and are checked by structck.py. Last line: EQUIV <module> OK | FAIL; exit code 0 / 1."""
import argparse
import multiprocessing
import os
import random
import sys
from collections.abc import Iterable, Iterator
from dataclasses import dataclass, field
from functools import cache
from pathlib import Path

sys.path.extend(str(Path(__file__).resolve().parent.parent / folder) for folder in ('tools', 'verify'))

import a64
import nso
from emulator import ENTRY_SP, HEAP_SIZE, IMAGE, Ending, Fault, Left, Machine, OutOfSteps, Registers, memory_difference, register_difference
from product import Product, load

NEEDED, EXTRA, STEPS = 2, 16, 400
MUTATIONS = 300
CHUNKS = 64   # fixed, so that the result depends on the seed alone


@dataclass
class Result:
    site: int
    effective: int = 0
    differences: list[str] = field(default_factory=list[str])


class Pair:
    """Both sides of a site"""

    def __init__(self, product: Product, image: bytes, seed: int) -> None:
        heap = random.Random(seed).randbytes(HEAP_SIZE)
        self.product = product
        self.original = Machine(product, product.expected, heap, rewritten=False)
        self.rewritten = Machine(product, image, heap, rewritten=True)
        self.rewritten.deliver_signals()
        self.inside = range(0)
        for side in (self.original, self.rewritten):
            side.stop_at(IMAGE, side.end - IMAGE, self.leaves)

    def leaves(self, address: int) -> Ending | None:
        offset = address - IMAGE
        return None if offset in self.inside or offset >= self.product.patch_off else Left(offset)

    def trial(self, site: int, registers: Registers) -> tuple[bool, str]:
        """Whether it got to an end, and what differed"""
        self.inside = range(site, self.product.windows.get(site, site + 4))
        endings = [side.run(site, registers, STEPS) for side in (self.original, self.rewritten)]
        if endings[0] != endings[1]:
            return True, f'{endings[0]} but {endings[1]}'
        if isinstance(endings[0], Fault | OutOfSteps):
            return False, ''
        before, after = self.original.registers(), self.rewritten.registers()
        odd = register_difference(before, after) + memory_difference(self.original, self.rewritten, before.sp)
        if site in self.product.calls:   # the block carries the target in x17, which a call may lose
            odd = [name for name in odd if name != 'x17']
        return True, ', '.join(odd)

    def force(self, site: int, rng: random.Random) -> Iterator[tuple[bool, str]]:
        """An exclusive section with each of its branches, but the one on the store's status, taken and not taken"""
        original = a64.decode(self.product.expected[site:self.product.windows[site]], site)
        block = self.product.code(self.product.block(site), 16)
        copy = next(i for i in range(len(block)) if block[i].mnemonic.startswith('ldaxr') or block[i].mnemonic.startswith('ldaxp'))
        for i, ins in enumerate(original[:-1]):
            if not ins.is_conditional:
                continue
            moved = self.product.code(block[copy].address + 4 * i, 1)[0]
            for taken in (False, True):
                for side, branch in ((self.original, ins), (self.rewritten, moved)):
                    side.put_code(branch.address, a64.b(branch.address, branch.target) if taken else a64.NOP)
                yield from (self.trial(site, state) for state in ordinary_states(rng))
            self.original.put_code(ins.address, ins.word)
            self.rewritten.put_code(moved.address, moved.word)


def state(rng: random.Random, bits: int, x18: int | None = None) -> Registers:
    """Registers of so many random bits: addresses of the heap, all of 16-byte alignment as the exclusive pairs need it, or anything"""
    values = [rng.getrandbits(bits) & (~15 if bits < 64 else ~0) for _ in range(31)]
    if x18 is not None:
        values[18] = x18
    thread, region = (rng.randrange(0x10_0000) & ~15 for _ in range(2))
    return Registers(tuple(values), tuple(rng.getrandbits(128) for _ in range(32)), ENTRY_SP, rng.randrange(16) << 28, thread, region)


def ordinary_states(rng: random.Random) -> list[Registers]:
    return [state(rng, 16), state(rng, 23), state(rng, 16), state(rng, 23)]


def states(rng: random.Random, product: Product, site: int) -> Iterable[Registers]:
    if site in product.tables:
        table, entries = product.tables[site]
        return [state(rng, 16, IMAGE + table + 4 * rng.randrange(entries)) for _ in range(NEEDED * 4)]
    if site in product.calls:
        return [state(rng, 16, IMAGE + 4 * rng.randrange(product.original.text_end // 4)) for _ in range(NEEDED * 2)]
    first = [state(rng, 16), state(rng, 23), state(rng, 64)]
    if a64.decode(product.expected[site:site + 4], site)[0].is_conditional:
        first += [state(rng, 16, 0), state(rng, 16, (1 << 64) - 1)]
    return first


def check(pair: Pair, rng: random.Random, site: int) -> Result:
    result = Result(site)
    trials = [pair.trial(site, registers) for registers in states(rng, pair.product, site)]
    while sum(effective for effective, _ in trials) < NEEDED and len(trials) < EXTRA:
        trials.append(pair.trial(site, state(rng, 23 if len(trials) % 2 else 16)))
    if site in pair.product.windows:
        trials += pair.force(site, rng)
    result.effective = sum(effective for effective, _ in trials)
    result.differences = [difference for _, difference in trials if difference]
    return result


def mutate(product: Product, rng: random.Random) -> tuple[bytes, list[int]]:
    """Ordinary blocks broken: the borrowed registers not given back, or no jump back"""
    given_back = 9 if product.android else 8   # after the pair is saved, x18 loaded, the instruction and x18 stored
    ordinary = [site for site, kind in sorted(product.sites.items())
                if kind == 'x18' and product.code(product.block(site) + 4 * given_back, 1)[0].mnemonic == 'ldp']
    chosen = sorted(rng.sample(ordinary, min(MUTATIONS, len(ordinary))))
    image = bytearray(product.image)
    for i, site in enumerate(chosen):
        at = product.block(site) + 4 * (given_back + i % 2)
        image[at:at + 4] = a64.NOP.to_bytes(4, 'little')
    return bytes(image), chosen


@dataclass(frozen=True)
class Job:
    product: Product
    image: bytes
    seed: int
    sites: list[int]


JOBS: list[Job] = []   # what the forked workers take their part of


@cache
def pair_of(index: int) -> Pair:
    return Pair(JOBS[index].product, JOBS[index].image, JOBS[index].seed)


def work(part: tuple[int, int]) -> list[Result]:
    job = JOBS[part[0]]
    return [check(pair_of(part[0]), random.Random(f'{job.seed} {site}'), site) for site in job.sites[part[1]::CHUNKS]]


def run(job: Job, processes: int) -> list[Result]:
    JOBS.append(job)
    with multiprocessing.get_context('fork').Pool(processes) as pool:
        parts = pool.imap_unordered(work, [(len(JOBS) - 1, i) for i in range(CHUNKS)])
        return sorted((result for part in parts for result in part), key=lambda result: result.site)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('folder', type=Path)
    parser.add_argument('name')
    parser.add_argument('module', type=Path)
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    options = parser.parse_args()
    product = load(options.folder, options.name, options.module)
    sites = sorted({site for site, kind in product.sites.items() if kind not in ('svc', 'cntpct', 'ctr')} | product.windows.keys())
    results = run(Job(product, product.image, options.seed, sites), options.jobs)
    different = [result for result in results if result.differences]
    untested = [result for result in results if not result.effective]
    broken, chosen = mutate(product, random.Random(options.seed))
    missed = [result.site for result in run(Job(product, broken, options.seed, chosen), options.jobs) if not result.differences]
    for result in different[:30]:
        text = a64.decode_word(nso.u32(product.expected, result.site), result.site).text
        print(f'DIFF {result.site:#x} {text}: {result.differences[0]}')
    for result in untested[:30]:
        print(f'UNTESTED {result.site:#x}')
    for site in missed:
        print(f'MISSED {site:#x}: a broken block passed')
    failed = bool(different or untested or missed)
    print(f'EQUIV {product.name} {"FAIL" if failed else "OK"} sites={len(results)} sections={len(product.windows)} different={len(different)} '
          f'untested={len(untested)} broken_on_purpose={len(chosen)} missed={len(missed)}')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
