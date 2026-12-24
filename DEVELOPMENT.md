# Development notes

Where the work stands and how to pick it up again, on this machine or a new one. The repository holds all code, tools and notes; what it
does not hold (and must not: keys, dumps, anything derived from the game) is listed below with the way to get it back. Beside this file:
[docs/plan.md](docs/plan.md) (what is left to do, by what each item needs), [docs/plan-done.md](docs/plan-done.md) (every finished plan item in
a few lines; code comments and commit subjects cite them as "plan item N") and [docs/sources.md](docs/sources.md) (the projects we draw from,
how far each was read, what was taken and what not).

## Restoring a working copy

```sh
git clone https://github.com/iceorange-dev/manosaba-mobile.git "manosaba ios" && cd "manosaba ios"   # work on main, which tracks origin/main
git remote add upstream https://github.com/jhaizhou-ops/d2r-mobile.git      # fetch only, never push there
```

Then the machine: [PORTING.md § 0](PORTING.md#0-machine-and-workspace) (Xcode, Homebrew packages, the Python venv, the shader translator).
This working copy uses `DM_ROOT=<repo>/work` (git ignores `work/`).

| Not in git | Where it lived | How to get it back |
|---|---|---|
| Console keys | `keys/` | From your own console; keep your own backup |
| Game dump (NSP, ExeFS, RomFS) | `dump/`, `extracted/2.0.4b/` | [PORTING.md § 1](PORTING.md#1-dump-the-game-from-your-console): `tools/game_extract.sh keys/prod.keys <out dir> dump/*.nsp` rebuilds ExeFS and RomFS from the two NSPs. `work/data/switch/manosaba-2.0.4b/RomFS` was a link to `extracted/2.0.4b/RomFS` |
| System fonts | `work/data/switch/sysfont` | PORTING.md § 1 (nxdumptool, system data titles 0100000000000810–814) |
| Console and SD card backups | `sd_backup_*/` | Only your own backup |
| Product (rewritten modules) | `work/build/cache/dm/out/…` | `tools/build_product.sh && verify/regress.sh` |
| Shaders, stage map | `work/build/…` (paths in `games/<id>/game.json`) | PORTING.md § 3 |
| App icon | `workspace.icon` | Your own 1024×1024 PNG of the game's icon |
| Device saves | Device `Documents/save`; copies in `work/run/ios/*_save_*` | Files app → this app → `save`, or `devicectl device copy from` |
| iOS signing settings | `ios/local.env` | From `ios/local.env.example`. Keep the bundle ID of the installed app (`xcrun devicectl device info apps --device <id>`): another bundle ID is another app with an empty data container |

Keep `keys/`, the dump, the backups and the device saves in a separate private backup (for example an encrypted external disk); they stay
out of git by design.

## Testing

Check a working copy with `tools/test.py` (`host`, `gfx`, `tex`, `tools`; `-k NAME` for some), `verify/regress.sh --fuzz`, `tools/audit_public.py`, then a
Mac run (README, Getting started) and `ios/run.sh ipa`. Android: `make -C android lib test apk` (NDK r30), and with the test phone connected and unlocked
`make -C android run-tests` and `android/run.sh`. The CI runs what needs no game files and no GPU, and lints the Python.

**The rules the code is held to** (2026-12-25), kept by the compiler and the linters rather than by care:
- C: `-Wall -Wextra -Wswitch-enum -Werror`. A variant is a tagged union, and a switch over its tag names every case and has no `default`, so a new case
  does not build until everything handles it (`gfx/nvn/nvn_obj.h` `command`).
- Python: ruff (complexity at most 10, 12 branches, 5 arguments, 50 statements a function; every type said; no silent excepts, no commented-out code) and
  pyright's strict mode, in `pyproject.toml`. The shader chain's files are left out until the chain changes: its version is a hash over them.
- One way to do a thing: no switch that picks between two implementations, no code for a case the game cannot reach. A measurement belongs to Instruments
  or Xcode's GPU capture, not to a counter in the source.
- Settings are fields of one value (`host/config.h`); nothing else reads the environment.
- A comment says what the code cannot: a fact about the console, the game or the system.

**How a change is made.** One plan item at a time, each with a unit test. That the test can fail is shown while writing it, by breaking the code
once; the broken version is not kept. A batch ends with `tools/test.py`, the tool tests, the public audit, `verify/regress.sh --fuzz` when the
rewriter or the rules changed, the IPA, the Android app and its tests (on the phone when it is connected), and a run of the game (the
prologue, the first trial) whose pictures match the batch before; then one commit whose subject starts with "Plan batch N". A change to
`tools/patch_nso.py` or `rules.py` changes the rewriter stamp, so the products are built again. The repository is public:
`tools/audit_public.py` checks the git index before every push.

**How the plan is kept.** A batch's record is its commit message: what changed, the measurements, the test results. The documents keep only
the outcome. [docs/plan.md](docs/plan.md) holds what is left, at most three lines an item, and an item leaves it when nothing is left;
[docs/plan-done.md](docs/plan-done.md) gets one record an item, one to three lines: what was done, the number that shows it or decided against
it, where it lives, whose work it follows. No batch entries, no test counts, no history of how it was found; a number is written in one place.
The status below carries its date and is rewritten when the devices or the state change.

- **A memory limit kill on iOS** leaves no crash report as a rule (JetsamEvent reports are rate-limited, the crash is "non-actionable"). With the
  device connected: `sudo /usr/bin/log collect --device-udid <UDID> --start '<yyyy-mm-dd hh:mm:ss>' --output kill.logarchive`, then
  `/usr/bin/log show kill.logarchive | grep -E 'ReportSystemMemory|killed by jetsam'`.
- **Performance on the iPhone**: compare builds in pairs run one after the other, each after a rest, and judge the sustained rate after the
  first minute (the phone allows a burst of about 60 s, see below). Capped frames lower the clocks, so GPU milliseconds at a held rate
  understate a saving (it shows as a lower clock).
- **Pitfalls**: zsh has a `log` builtin (use `/usr/bin/log`); zsh does not split words (`set -- $var` does not do what bash does); make compares
  modification times, so two edits within one second can skip a rebuild; copy a host binary elsewhere before a long test if you will rebuild
  the host meanwhile; Apple's Metal HUD crashes with `CAMetalDisplayLink` on iOS 18.6 (keep it off there).

## Where the work stands (2026-12-25)

The repository is manosaba's alone, on iOS and Android, since 2026-11-24 (the tag `totk-last` is the last commit with the other game it ran), and the game
stays at 16:9 (the user, 2026-11-25). On 2026-12-25 the code was cut from 73,500 lines to under a third of that at the user's request (plan item 332):
the Metal 4 backend with its render pass rewrites gave way to one small backend on the classic API, the host's services, the Vulkan backend, the apps and
the tools were rewritten smaller, and every diagnostic switch left.

Since then: on the Mac the story, the first trial and a run in a window, with the pictures of before. **No phone has run it yet.** Supported: iOS 18 and
macOS 15 and later. Devices: a Mac with an M5; the test phone, an iPhone Air (iOS 27.0.1, a free developer account); the iPhone Duo for its two displays;
a Redmi K100 Pro Max (Android 17); earlier also an iPhone 17 Pro, an iPad mini 7 and an iPad Pro M4.

Open, beside what [docs/plan.md](docs/plan.md) lists:
1. **The game's own memory leak** (333). Every save load builds one more set of Naninovel's `ScriptManager` and `ResourceProviderManager`, and the old sets
   stay referenced: live data grows about 20 MB a load, the heap about 28 MB. The root reference is not found.
2. **A trial's loading peak**: 3,240 MB of RSS on the iPhone Air before the cut, not measured since. Without the increased memory limit an iPad mini 7
   allows about 3.4 GB and an A16 iPad 3,071 MB (killed at a trial's start).
3. Compute shaders have not been seen running; keyboard, mouse and controllers are untested with this game.
