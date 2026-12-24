"""Structure check of a rewritten module: structck.py <product folder> <module> <NSO>

Nothing is run. An independent disassembler (llvm-objdump: Xcode's, or the one in $LLVM_BIN) names the words that cannot run as they are, then:
  1 outside the text nothing changed but the cuts, and zeros lie between the image and the patch area
  2 in the text exactly the sites, the first word of each exclusive section and the observed functions changed (after the cuts and acquire loads)
  3 the sites are exactly the words the disassembler names, in their kinds, and the acquire loads exactly its plain load-exclusives
  4 the patch area holds no such word but the reads of the thread register
  5 every call of the host is the template, instruction for instruction, with its row in gates.tsv; a cut calls the host at a function's start only
  6 every exclusive section is entered at its load only; its copy is the original with one register for x18; its exits store x18 and go where it goes
What the other blocks do is compared by running them (equiv.py). The last line is STRUCT <module> OK | FAIL; exit code 0 / 1."""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.extend(str(Path(__file__).resolve().parent.parent / folder) for folder in ('tools', 'verify'))

import a64
import nso
from a64 import Ins
from product import Product, load

UNRUNNABLE = {   # the kinds of sites, by how the independent disassembler writes them
    'svc': r'svc\s', 'tpidr_r': r'mrs\s.*tpidr_el0', 'tpidr_w': r'msr\s+tpidr_el0', 'tpidrro_r': r'mrs\s.*tpidrro_el0',
    'cntpct': r'mrs\s.*cntpct_el0', 'ctr': r'mrs\s.*\bctr_el0', 'x18': r'.*\b[xw]18\b'}
PLAIN_EXCLUSIVE = r'ldx[rp][bh]?\s'
FILTER = r'[xw]18|tpidr|svc|cntpct|ctr_el0|ldx[rp]'
CACHE_TYPE = 0xD2A00080   # movz xN, #4, lsl #16


def objdump() -> str:
    if folder := os.environ.get('LLVM_BIN'):
        return f'{folder}/llvm-objdump'
    return subprocess.run(['xcrun', '--find', 'llvm-objdump'], capture_output=True, text=True, check=True).stdout.strip()


def kind_of(text: str) -> str | None:
    return next((kind for kind, pattern in UNRUNNABLE.items() if re.match(pattern, text)), None)


def independent(code: bytes, address: int) -> dict[int, str]:
    """The words of interest in code, in llvm's reading"""
    with tempfile.TemporaryDirectory() as folder:
        (Path(folder) / 'code.bin').write_bytes(code)
        source = '.text\n.incbin "code.bin"\n'
        assemble = ['clang', '-target', 'arm64-apple-macos', '-c', '-x', 'assembler', '-', '-o', 'code.o']
        subprocess.run(assemble, cwd=folder, input=source, text=True, check=True)
        disassemble = ['sh', '-c', '"$0" -d --no-show-raw-insn code.o | grep -iE "$1"', objdump(), FILTER]
        listing = subprocess.run(disassemble, cwd=folder, capture_output=True, text=True, check=False).stdout
    found = re.findall(r'^\s*([0-9a-f]+):\s+([^/<\n]+)', listing.lower(), re.M)
    return {address + int(at, 16): text.strip() for at, text in found if kind_of(text) or re.match(PLAIN_EXCLUSIVE, text)}


def changed_words(before: bytes, after: bytes, end: int) -> set[int]:
    changed: set[int] = set()
    for page in range(0, end, 0x1000):
        if before[page:page + 0x1000] != after[page:page + 0x1000]:
            changed.update(at for at in range(page, min(page + 0x1000, end), 4) if before[at:at + 4] != after[at:at + 4])
    return changed


def check_image(product: Product) -> list[str]:
    end, base = product.original.text_end, product.patch_off
    problems = [] if product.image[end:base] == product.expected[end:] else ['data changed outside the cuts']
    want = {*product.sites, *product.windows, *product.observed}
    if odd := changed_words(product.expected, product.image, end) ^ want:
        problems.append(f'text changed without a site, or a site did not change: {sorted(map(hex, odd))[:5]}')
    for site, kind in product.sites.items():
        word = nso.u32(product.expected, site)
        if kind == 'ctr' and nso.u32(product.image, site) != CACHE_TYPE | word & 31:
            problems.append(f'{site:#x}: the cache type is not the constant')
    return problems


def check_coverage(product: Product) -> list[str]:
    listing = independent(product.original.image[:product.original.text_end], 0)
    inside = {at for first, end in product.windows.items() for at in range(first, end, 4)}
    in_cuts = {at for offset, new in product.cuts.items() for at in range(offset, offset + len(new), 4)}
    named = {at: kind for at, text in listing.items() if at not in inside and (kind := kind_of(text))}
    sites = {at: kind for at, kind in product.sites.items() if at not in in_cuts}
    odd = [at for at in named.keys() | sites.keys() if named.get(at) != sites.get(at)]
    problems = [f'{at:#x}: {listing.get(at)} is listed as {sites.get(at)}' for at in odd[:5]]
    plain = {at for at, text in listing.items() if re.match(PLAIN_EXCLUSIVE, text)} - in_cuts
    if plain != set(product.acquired) or any(nso.u32(product.original.image, at) != word for at, word in product.acquired.items()):
        problems.append('the acquire loads are not the plain load-exclusives')
    allowed = UNRUNNABLE['tpidr_r' if product.android else 'tpidrro_r']
    left = {at: text for at, text in independent(product.image[product.patch_off:], product.patch_off).items() if not re.match(allowed, text)}
    return problems + [f'the patch area holds {text} at {at:#x}' for at, text in left.items()][:5]


def check_gate(product: Product, site: int, kind: str, argument: int, then: list[str]) -> str | None:
    template = ['stp x29, x30, [sp, #-0x10]!', *product.slot_text(30, 29, 'KGATE'), 'ldr x30, [x30]', 'ldr x29, [sp]', 'blr x30']
    returns_to = product.block(site) + 4 * len(template)
    template += ['ldp x29, x30, [sp], #0x10', *then, f'b #{site + 4:#x}']
    if [ins.text for ins in product.code(product.block(site), len(template))] != template:
        return f'{site:#x}: the block is not a call of the host'
    if product.gates.get(returns_to) != (kind, argument, site):
        return f'{site:#x}: gates.tsv has {product.gates.get(returns_to)}'
    return None


def check_gates(product: Product) -> list[str]:
    starts = set(nso.function_starts(product.original))
    problems: list[str | None] = []
    calls = {site: kind for site, kind in product.sites.items() if kind in ('svc', 'cntpct')}
    for site, kind in calls.items():
        word = nso.u32(product.expected, site)
        problems.append(check_gate(product, site, kind, word >> 5 & 0xFFFF if kind == 'svc' else word & 31, []))
    for site, number in product.observed.items():
        problems.append(check_gate(product, site, 'obs', number, [a64.decode(product.expected[site:site + 4], site)[0].text]))
    for offset, new in product.cuts.items():
        if new[:4] == (0xD4000001 | int.from_bytes(new[:4], 'little') & 0x1FFFE0).to_bytes(4, 'little'):
            number = int.from_bytes(new[:4], 'little') >> 5 & 0xFFFF
            if not (0x80 <= number <= 0xFF and new[4:] == a64.RET.to_bytes(4, 'little') and offset in starts):
                problems.append(f'cut {offset:#x}: a call of the host is svc #0x80 to #0xff and ret, at the start of a function')
    if len(product.gates) != len(calls) + len(product.observed):
        problems.append('gates.tsv has rows of no site')
    return [problem for problem in problems if problem]


def check_section(product: Product, first: int, end: int) -> str | None:
    """An exclusive section's block: x18 loaded into a register, the copy, then an exit for its end and each target outside it"""
    code = a64.decode(product.expected[first:end], first)
    block = product.block(first)
    begin = product.code(block, 1)[0].text
    saved = re.fullmatch(r'stp x(\d+), x(\d+), \[sp, #-0x10\]' + ('!' if product.android else ''), begin)
    if not saved:
        return f'{first:#x}: the section begins with {begin}'
    value, slot = int(saved[1]), int(saved[2])
    restore = f'ldp x{value}, x{slot}, ' + ('[sp], #0x10' if product.android else '[sp, #-0x10]')
    before = [begin, *product.slot_text(slot, value, 'K18'), f'ldr x{value}, [x{slot}]']
    if [ins.text for ins in product.code(block, len(before))] != before:
        return f'{first:#x}: the section does not load x18 first'
    start = block + 4 * len(before)

    def leads_to(address: int, target: int) -> bool:
        return [ins.text for ins in product.code(address, 3)] == [f'str x{value}, [x{slot}]', restore, f'b #{target:#x}']

    def same(ins: Ins, copied: Ins) -> bool:
        text = re.sub(r'\b([xw])18\b', rf'\g<1>{value}', ins.text)
        if not ins.is_branch:
            return copied.text == text
        if copied.text.rpartition('#')[0] != text.rpartition('#')[0]:
            return False
        return copied.target == start + ins.target - first if first <= ins.target < end else leads_to(copied.target, ins.target)

    if {value, slot} & {register for ins in code for register in ins.registers}:
        return f'{first:#x}: the section uses its scratch registers'
    if not all(same(*pair) for pair in zip(code, product.code(start, len(code)), strict=True)) or not leads_to(start + end - first, end):
        return f'{first:#x}: the copy is not the section'
    return None


def check_sections(product: Product) -> list[str]:
    problems = [problem for first, end in product.windows.items() if (problem := check_section(product, first, end))]
    inner = {at: (first, end) for first, end in product.windows.items() for at in range(first + 4, end, 4)}
    with memoryview(product.expected)[:product.original.text_end] as text, text.cast('I') as words:
        for i, word in enumerate(words):
            called = word & 0xFC000000 == 0x94000000
            target = a64.branch_target(word & 0x7FFFFFFF if called else word, 4 * i)
            if target in inner and (called or not inner[target][0] <= 4 * i < inner[target][1]):
                problems.append(f'{4 * i:#x} enters the exclusive section at {inner[target][0]:#x} in its middle')
    return problems


def main() -> int:
    product = load(Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]))
    problems = [*check_image(product), *check_coverage(product), *check_gates(product), *check_sections(product)]
    for problem in problems[:30]:
        print('FAIL', problem)
    print(f'STRUCT {product.name} {"FAIL" if problems else "OK"} sites={len(product.sites)} sections={len(product.windows)} '
          f'acquire={len(product.acquired)} cuts={len(product.cuts)} gates={len(product.gates)} problems={len(problems)}')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
