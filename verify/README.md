# verify: are the rewritten modules the originals?

`tools/patch_nso.py` changes a few thousand instructions per module so that the game's code runs under Apple's or Android's kernel. These checks
compare its product with the dumped modules; the game is not run.

```sh
verify/regress.sh --fuzz [product folder]    # about two minutes; the last line is REGRESS OK or REGRESS FAIL
```

| Check | What it compares |
|---|---|
| `structck.py` | Without running anything: the changed words are exactly those an independent disassembler (Xcode's `llvm-objdump`) says cannot run as they are, the calls of the host equal their template, exclusive sections are copied word for word |
| `equiv.py` | Every site: the original instruction and its block, in Unicorn, from the same random state, with a signal delivered before each instruction. Some blocks are then broken on purpose, and every one must be found |
| `fnfuzz.py` (`--fuzz`) | Every function with a site, whole, in the original and in the rewritten image |
| `gatefn/` | The host's gate (`host/runtime/entry.S`): what a call may change, for every row of `gates.tsv` |

`product.py` reads a product, `emulator.py` is one side of a comparison. `tools/tests/t_rewriter.py` runs all of it on a module assembled there, and on
damaged products the checks must refuse. Whether the host answers the game as the console does is another question: play it.
