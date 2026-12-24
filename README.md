# 魔法少女ノ魔女裁判 (manosaba) on iPhone, iPad and Android, natively

This runs the Nintendo Switch game **魔法少女ノ魔女裁判** (manosaba), version 2.0.4b, on iPhone, iPad, Android and Mac without emulating a CPU: the console and
these devices execute the same aarch64 code. The few instructions their kernels refuse are rewritten ahead of time, the shaders are translated ahead
of time, and the console's system services and its graphics API, NVN, are implemented here, on Metal and Vulkan.

**No game content is in this repository.** You dump your own copy from your own console, and everything made from it stays on your machine.

## State (2026-12-25)

| Device | Played |
|---|---|
| Mac, macOS 26 | The story and the first trial at 60 fps, with the code as it is now |
| iPhone and iPad, iOS 18 or later, A14 or M1 or newer | The start of the story at 60 fps and the first trial; before the code was rewritten on 2026-12-25 also the movie, touch, saves |
| Android 15 or later (a Redmi K100 Pro Max, Adreno 840) | The story's start and the first trial at 60 fps, touch, saves, the settings, the background; controllers before the rewrite |

- The picture is 16:9, as on the console.
- The game itself leaves some 20 MB behind at each save load. After about two hours a trial no longer fitted an 8 GB iPad: restart the app before
  that.
- Never tried: saves in iCloud, which need a paid developer account; keyboard and controllers on Apple's devices.

## Documents

| Document | Holds |
|---|---|
| [SETUP.md](SETUP.md) | The steps from your console to your device |
| [DEVELOPMENT.md](DEVELOPMENT.md) | Where things are, the rules, the reasons for the design |
| [PLAN.md](PLAN.md) | What is left to do |
| [CREDITS.md](CREDITS.md) | Whose work this stands on, and the licences |

## Reporting problems

Open an [issue](https://github.com/iceorange-dev/manosaba-mobile/issues/new/choose); the form asks for what is needed. On iOS, attach the file from
touch and hold on the app's icon → Export Diagnostics. Never attach game files, keys, dumps, rewritten modules or IPAs.

## Legal

For games you own, dumped from your own console. An independent, non-commercial project, not affiliated with or endorsed by Nintendo or any game
publisher; Nintendo Switch is a trademark of Nintendo. The code is under the [MIT licence](LICENSE), a fork of
[d2r-mobile](https://github.com/jhaizhou-ops/d2r-mobile).
