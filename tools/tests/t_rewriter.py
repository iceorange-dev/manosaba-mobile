"""The rewriter and its checks on a module assembled here, for both targets; damaged products and modules it cannot handle are refused."""
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from collections.abc import Callable
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
sys.path.extend(str(REPO / folder) for folder in ('tools', 'verify'))

import a64
import nso
import patch_nso
import product

SOURCE = """
    svc #0x40                       // 0x100: what the kernel or the thread register would answer
    mrs x0, tpidr_el0
    msr tpidr_el0, x1
    mrs x16, tpidrro_el0
    mrs x1, cntpct_el0
    mrs x2, ctr_el0
    mrs x3, nzcv
    ret
.p2align 8
    mov w18, #5                     // 0x200: x18 in ordinary instructions
    cmp x18, x3
    bfi x17, x18, #23, #1
    cbz w18, 1f
    tbnz x18, #40, 1f
    adr x18, #0x20
    adrp x18, #0x3000
1:  ldr x18, [x0, x18]
    ret
.p2align 8
    ldrh w1, [x17, x16, lsl #1]     // 0x300: a table of branches, and two calls through function pointers
    adr x18, #12
    add x18, x18, x1, lsl #2
    br x18
    ldr x18, [x0]
    blr x18
    ldr x18, [x0]
    br x18
.p2align 8
1:  ldxr x18, [x0]                  // 0x400: exclusive sections; the first has a way out, the second comes after data
    cmp x18, x1
    b.ne 2f
    stxr w3, x2, [x0]
    cbnz w3, 1b
2:  clrex
    b 3f
    .long 0xffffffff
3:  ldaxr w1, [x0]
    add w1, w1, w18
    stlxr w3, w1, [x0]
    cbnz w3, 3b
    ldxrb w2, [x0]
    ret
.p2align 8
    stp x29, x30, [sp, #-0x20]!     // 0x500: x18 with sp
    ldr x18, [sp, #8]
    str w18, [sp, #0x1c]
    stp x17, x18, [sp, #0x1f0]
    ldp w17, w18, [sp, #0xf4]
    stp x18, x19, [sp, #-0x30]!
    ldp x18, x19, [sp], #0x10
    add x18, sp, #0x40
    ldur x18, [sp, #4]
    mov x9, sp
    sub x18, x9, x1
    mov sp, x18
    mov sp, x9
    ret
.p2align 8
    sub sp, sp, #0xa0               // 0x600: observed (OBS); 0x700: a call of the host in its place (CUTS)
    ret
.p2align 8
    mov w0, #7
    ret
.p2align 8
"""
SITES = {0x100: 'svc', 0x104: 'tpidr_r', 0x108: 'tpidr_w', 0x10C: 'tpidrro_r', 0x110: 'cntpct', 0x114: 'ctr', 0x700: 'svc',
         **dict.fromkeys([*range(0x200, 0x220, 4), *range(0x304, 0x320, 4), *range(0x504, 0x524, 4), 0x528, 0x52C], 'x18')}
WINDOWS = {0x400: 0x414, 0x420: 0x430}
BUILD_ID = bytes(range(16)).hex()
RULES = f"""
CUTS = {{'{BUILD_ID}': [(0x700, 'e0008052c0035fd6', '011000d4c0035fd6', 'a call of the host')]}}
OBS = {{'{BUILD_ID}': [(0x600, 1, 'd10283ff', 'observed')]}}
"""


def assemble(source: str) -> bytes:
    with tempfile.TemporaryDirectory() as folder:
        made = Path(folder) / 'code.o'
        subprocess.run(['clang', '-target', 'arm64-apple-macos', '-c', '-x', 'assembler', '-', '-o', str(made)], input=source, text=True, check=True)
        blob = made.read_bytes()
    size, offset = struct.unpack_from('<QI', blob, 32 + 72 + 40)   # the first section of a Mach-O object's one segment
    return blob[offset:offset + size]


def module(source: str) -> bytes:
    """An NSO: a header, the source from 0x100 on with a function every 0x100 bytes, nops for the branches to reach; a function table; data"""
    code = assemble(source)
    table = 0x50000
    head = struct.pack('<II4si8xi', a64.NOP, 8, b'MOD0', table + 0x1000 - 8, table - 8).ljust(0x100, b'\0')
    text = head + code + a64.NOP.to_bytes(4, 'little') * ((table - len(head + code)) // 4)
    functions = range(0x100, 0x100 + len(code), 0x100)
    rows = b''.join(struct.pack('<ii', at - table, 0) for at in functions)
    rodata = (nso.PC_RELATIVE_TABLE + struct.pack('<II', 0, len(functions)) + rows).ljust(0x1000, b'\0')
    dynamic = struct.pack('<6q', 5, table, 6, table, 0, 0)   # no symbols
    parts, header, offset = ((0, text), (table, rodata), (table + 0x1000, dynamic.ljust(0x1000, b'\0'))), bytearray(0x100), 0x100
    header[:4], header[0x40:0x50] = b'NSO0', bytes.fromhex(BUILD_ID)
    for i, (address, part) in enumerate(parts):
        struct.pack_into('<III', header, 0x10 + 0x10 * i, offset, address, len(part))
        struct.pack_into('<I', header, 0x60 + 4 * i, len(part))
        offset += len(part)
    return bytes(header) + b''.join(part for _, part in parts)


def run(script: str, *arguments: str | Path) -> tuple[int, str]:
    done = subprocess.run([sys.executable, '-I', str(REPO / script), *map(str, arguments)], capture_output=True, text=True, check=False)
    return done.returncode, done.stdout + done.stderr


class Rewriter(unittest.TestCase):
    folder: Path

    @classmethod
    def setUpClass(cls) -> None:
        cls.folder = Path(cls.enterClassContext(tempfile.TemporaryDirectory()))
        (cls.folder / 'm').write_bytes(module(SOURCE))
        (cls.folder / 'rules.py').write_text(RULES)
        for target in ('apple', 'android'):
            code, log = run('tools/patch_nso.py', cls.folder / 'm', cls.folder / target, 'm', '--rules', cls.folder / 'rules.py', '--target', target)
            if code:
                raise AssertionError(log)

    def load(self, target: str) -> product.Product:
        return product.load(self.folder / target, 'm', self.folder / 'm')

    def test_sites(self) -> None:
        for target in ('apple', 'android'):
            made = self.load(target)
            self.assertEqual(made.sites, SITES)
            self.assertEqual(made.windows, WINDOWS)
            self.assertEqual((made.tables, made.calls), ({0x30C: (0x310, 1 << 16)}, {0x314, 0x31C}))
            self.assertEqual({at: a64.decode_word(word).mnemonic for at, word in made.acquired.items()}, {0x400: 'ldxr', 0x430: 'ldxrb'})
            self.assertEqual(sorted(gate[:2] for gate in made.gates.values()), [('cntpct', 1), ('obs', 1), ('svc', 0x40), ('svc', 0x80)])

    def test_android_lowers_sp(self) -> None:
        made = self.load('android')

        def block(site: int) -> str:
            return '; '.join(ins.text for ins in made.code(made.block(site), 14))

        self.assertRegex(block(0x504), r'^stp x0, x1, \[sp, #-0x10\]!; mrs x1, tpidr_el0; ldr x1, \[x1, #0x10\];.* ldr x0, \[sp, #0x18\]')
        self.assertIn('str x17, [sp, #0x200]; str x0, [sp, #0x208]', block(0x50C))
        self.assertIn('ldr w17, [sp, #0x104]; ldr w0, [sp, #0x108]', block(0x510))
        self.assertRegex(block(0x514), r'^stp x0, x1, \[sp, #-0x40\]!.* stp x0, x19, \[sp, #0x10\].* ldp x0, x1, \[sp\], #0x10')

    def test_checks_accept(self) -> None:
        for target in ('apple', 'android'):
            for check in ('structck', 'equiv', 'fnfuzz'):
                code, log = run(f'verify/{check}.py', self.folder / target, 'm', self.folder / 'm')
                self.assertEqual(code, 0, f'{target} {check}: {log}')

    def damaged(self, change: Callable[[bytearray, product.Product], None], check: str) -> str:
        with tempfile.TemporaryDirectory() as folder:
            copy = Path(shutil.copytree(self.folder / 'apple', Path(folder) / 'copy'))
            image = bytearray((copy / 'm.patched.bin').read_bytes())
            change(image, self.load('apple'))
            (copy / 'm.patched.bin').write_bytes(image)
            code, log = run(f'verify/{check}.py', copy, 'm', self.folder / 'm')
            self.assertEqual(code, 1, log)
            return log

    def test_checks_refuse(self) -> None:
        def put(image: bytearray, at: int, word: int) -> None:
            image[at:at + 4] = word.to_bytes(4, 'little')

        def original_word(image: bytearray, made: product.Product) -> None:
            put(image, 0x200, nso.u32(made.original.image, 0x200))

        def plain_load(image: bytearray, made: product.Product) -> None:
            put(image, 0x430, nso.u32(made.original.image, 0x430))

        def late_exit(image: bytearray, made: product.Product) -> None:
            """The first section's way out by its end lands one instruction late"""
            at = next(ins.address for ins in made.code(made.block(0x400), 40) if ins.text == 'b #0x414')
            put(image, at, a64.b(at, 0x418))

        def stray_store(image: bytearray, made: product.Product) -> None:
            """The block also stores into the slot three past x18's: its store goes to KGATE, the instruction before stores x18"""
            block = made.block(0x200)
            put(image, block + 4 * 6, a64.store(0, 1) | 3 << 10)

        def short_reach(image: bytearray, made: product.Product) -> None:
            """The pair kept too deep for a signal: at -256"""
            block = made.block(0x200)
            put(image, block, a64.store_pair(0, 1, a64.SP, -256))
            put(image, block + 4 * 8, a64.load_pair(0, 1, a64.SP, -256))

        self.assertRegex(self.damaged(original_word, 'structck'), 'FAIL text changed.*0x200')
        self.assertRegex(self.damaged(plain_load, 'structck'), 'FAIL text changed.*0x430')
        self.assertRegex(self.damaged(late_exit, 'structck'), 'FAIL 0x400: the copy is not the section')
        self.assertRegex(self.damaged(late_exit, 'equiv'), 'DIFF 0x400')
        self.assertRegex(self.damaged(stray_store, 'equiv'), 'DIFF 0x200.*another slot')
        self.assertRegex(self.damaged(short_reach, 'equiv'), 'DIFF 0x200')

    def test_refuses(self) -> None:
        for source, reason in (   # for Android the last one, for Apple all others
                ('mrs x0, cntfrq_el0', 'system register'), ('mrs x0, cntvct_el0', 'system register'),
                ('ldp x18, x19, [sp], #0x40', 'moves sp too far'), ('stxr w1, x18, [x0]', 'cannot run in a block'),
                ('mov x18, x0\nbr x18', 'neither a branch table nor a function pointer'), ('add x18, x0, #1\nmov sp, x18', 'not a stack allocation'),
                ('b 1f\nldaxr x18, [x0]\n1: add x18, x18, #1\nstlxr w1, x18, [x0]', 'branches into the exclusive section'),
                ('ldp x17, x18, [sp, #-16]', 'a pair below sp')):
            path = self.folder / 'refused'
            path.write_bytes(module(f'{source}\nret\n.p2align 8\n'))
            rewriter = patch_nso.Rewriter(nso.load(path), patch_nso.Rules([], []), android=reason == 'a pair below sp')
            with self.assertRaisesRegex(patch_nso.Refused, re.escape(reason)):
                rewriter.run()


if __name__ == '__main__':
    unittest.main()
