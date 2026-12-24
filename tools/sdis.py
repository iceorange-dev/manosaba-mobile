#!/usr/bin/env python3
"""Reads a module's code with its symbols: sdis.py <NSO> <command> ...

  dis <symbol | 0xoffset> [count]   instructions, with the names of what they branch to
  sym <0xoffset>...                 which function an offset lies in
  find <text>                       the symbols whose name holds the text
  callers <symbol | 0xoffset>       the direct calls of a function
  xref <0xaddress>                  the adrp + add pairs that make an address

Offsets are the module's own, as in the host's log and in games/<id>/rules.py. Names of functions without a symbol are sub_<offset>."""
import argparse
import subprocess
import sys
from bisect import bisect_right
from collections.abc import Callable, Iterator
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import a64
import nso

STUB = 16   # bytes of a stub that jumps to an import: adrp x16, ldr x17, add x16, br x17


class Reader:
    def __init__(self, module: nso.Module) -> None:
        self.module = module
        self.names = {symbol.address: symbol.name for symbol in nso.symbols(module.image) if symbol.defined}
        self.imports = {entry.offset: entry.symbol.name for entry in nso.relocations(module.image) if entry.symbol and not entry.symbol.defined}
        self.starts = nso.function_starts(module)

    def words(self) -> Iterator[tuple[int, int]]:
        with memoryview(self.module.image)[:self.module.text_end] as text, text.cast('I') as words:
            yield from ((4 * i, word) for i, word in enumerate(words))

    def code(self, address: int, count: int) -> list[a64.Ins]:
        return a64.decode(self.module.image[address:address + 4 * count], address)

    def import_at(self, address: int) -> str | None:
        page, entry, *_ = self.code(address, STUB // 4)
        if page.text.startswith('adrp x16, ') and entry.text.startswith('ldr x17, [x16'):
            offset = entry.operands.partition('#')[2].rstrip(']')
            return self.imports.get(page.target + int(offset or '0', 0))
        return None

    def name(self, address: int) -> str:
        if imported := self.import_at(address):
            return f'{imported} (import)'
        at = bisect_right(self.starts, address) - 1
        start = self.starts[at] if at >= 0 else 0
        offset = f' + {address - start:#x}' if address != start else ''
        return self.names.get(start, f'sub_{start:x}') + offset

    def resolve(self, text: str) -> int:
        return int(text, 16) if text.startswith('0x') else next(address for address, name in self.names.items() if name == text)

    def dis(self, where: str, count: str = '200') -> Iterator[str]:
        for ins in self.code(self.resolve(where), int(count)):
            named = ins.is_branch or ins.mnemonic == 'bl' or ins.mnemonic == 'adr'
            yield f'{ins.address:#9x}  {ins.text}' + (f'   ; {self.name(ins.target)}' if named else '')

    def sym(self, *offsets: str) -> Iterator[str]:
        return (f'{offset}  {self.name(int(offset, 16))}' for offset in offsets)

    def find(self, text: str) -> Iterator[str]:
        return (f'{address:#x}  {name}' for address, name in sorted(self.names.items()) if text in name)

    def callers(self, where: str) -> Iterator[str]:
        target = self.resolve(where)
        for at, word in self.words():
            if word & 0x7C000000 == 0x14000000 and a64.branch_target(word & 0x7FFFFFFF, at) == target:
                yield f'{at:#x}  {self.name(at)}'

    def xref(self, address: str) -> Iterator[str]:
        target = int(address, 16)
        for at, word in self.words():
            if word & 0x9F000000 == 0x90000000 and (page := self.code(at, 1)[0]).target == target & ~0xFFF:
                register = page.operands.partition(',')[0]
                for ins in self.code(at + 4, 5):
                    if ins.mnemonic == 'add' and ins.operands.split(', ')[1:] == [register, f'#{target & 0xFFF:#x}']:
                        yield f'{ins.address:#x}  {self.name(ins.address)}'


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('module', type=Path)
    parser.add_argument('command', choices=('dis', 'sym', 'find', 'callers', 'xref'))
    parser.add_argument('arguments', nargs='+')
    options = parser.parse_args()
    reader = Reader(nso.load(options.module))
    commands: dict[str, Callable[..., Iterator[str]]] = {
        'dis': reader.dis, 'sym': reader.sym, 'find': reader.find, 'callers': reader.callers, 'xref': reader.xref}
    lines = '\n'.join(commands[options.command](*options.arguments))
    print(subprocess.run(['c++filt'], input=lines, capture_output=True, text=True, check=True).stdout)


if __name__ == '__main__':
    main()
