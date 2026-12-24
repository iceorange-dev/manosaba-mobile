# tools

Each file's first lines say how to use it. The Python tools need Python 3.14 and `requirements.txt`; workspace paths come from
`games/<id>/game.json` and are relative to `DM_ROOT`.

| File | What it does |
|---|---|
| `game_extract.sh` | Your game packages → ExeFS and RomFS (`game_extract/`, C# with LibHac). Reads only the keys all consoles share and prints none |
| `build_product.sh`, `patch_nso.py` | The rewriter: the game's modules → modules that run natively, with the game's `rules.py` |
| `rewriter_stamp.py` | The stamp that ties a product to the rewriter and rules it was made with |
| `gen_game.py` | `game.json` → the host's C profile, or one field for a script |
| `nso.py`, `a64.py` | A module's image, symbols and functions; AArch64 instructions. For the tools here and in `verify/` |
| `sdis.py` | Disassembly with symbols, callers, references: for reading a crash or finding a place for a rule |
| `audit_public.py` | Refuses keys and game data in what git would publish: run it before every push |
| `test.py` | All tests: `tools/test.py [-k NAME] [host gfx tex tools]` |

Python is checked by ruff and pyright (`pyproject.toml`): `ruff check` and `pyright` in the repository's folder.
