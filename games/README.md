# games — what is specific to a game

`games/<id>/` holds it; the one game is manosaba. `GAME=<id>` chooses it for `make`, `DM_GAME=<id>` for the scripts.

| File | What | Read by |
|---|---|---|
| `game.json` | The profile below | `tools/gen_game.py`: the host's `dm_game` (`host/game.h`) and the scripts |
| `rules.py` | What the rewriter changes beside the generic rewrite, by the module's build ID | `tools/patch_nso.py` |
| `*.c` | Code of the game's own in the host: `dm_game_boot()` runs on the guest's main thread right before `nnMain` | `host/Makefile` |

## game.json

| Field | Meaning |
|---|---|
| `id`, `title`, `version`, `program_id` | Names; the title ID, as the kernel reports it |
| `modules` | The modules in the order they are loaded (`rtld` is the host) |
| `language`, `languages` | The default answer of `nn::oe::GetDesiredLanguage`; those the game has (`DM_LANG`, the app's language setting) |
| `screen` | The console's picture |
| `guest_heap_mb`, `npdm` | The heap region on iOS; the process's memory and priorities, from `main.npdm` |
| `device_api`, `depth_mode`, `nvn_c2` | The NVN version reported; the depth convention the shaders are built for; where they read handles in constant bank 2, `["0x offset", slots]` a table |
| `romfs` | Key files with their sizes and a folder's file count and bytes: a wrong version or half a copy is seen before the game starts |
| `save_sync` | The save files iCloud keeps, as globs |
| `workspace` | Paths under `DM_ROOT`: `exefs`, `romfs`, `sysfont` (your dump), `product`, `shader_capture`, `msl_mac`, `msl_ios` (generated), `icon` |

## rules.py

- `CUTS`: `(offset, original hex, new hex, reason)`; the original bytes are checked first. A cut may put `svc #n`, n from 0x80 to 0xff, at a function's
  start or in place of a call: the game's C code handles it with `dm_host_call_register(n, fn)` (`host/hle.h`).
- `OBS`: before the instruction at an offset the host is called; `gate_obs_set(id, fn)` (`host/dm.h`) attaches a callback that only reads.

`verify/` checks every rule, without and with running it.

## manosaba

魔法少女ノ魔女裁判, Switch version 2.0.4b, Unity 6000.0.72f1 (IL2CPP). Its cuts turn on Unity's touchscreen, show the witch book's "present evidence" button,
which the game hides on consoles, and hand `Screen.SetResolution` and the display's size to `graphics.c`, which renders at the resolution chosen in the
settings.
