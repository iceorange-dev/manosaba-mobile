# host — loader and system services

The host runs the game's own aarch64 code: it loads the modules the rewriter prepared (`tools/patch_nso.py`), plays the part of Horizon's `rtld`, and
provides what the game calls: the kernel's system calls, the `nn::` services, and through `gfx/` the graphics API. The same sources build the Mac's
command-line host, the iOS app (`ios/`) and the Android app (`android/`). Every file starts by saying what it does.

```sh
make -C host && tools/test.py host
DM_ROOT=~/dm-work DM_SAVE=/tmp/save DM_TEMP=/tmp/temp host/dmhost [product folder]    # no window, no sound
```

## How the game starts

1. `runtime/main.c`, `runtime/loader.c`: map each module, check that the product was made by this checkout's rewriter, relocate, resolve imports (the
   host's functions by mangled name; one that nobody defines gets a stub that says in red when it is called), set the permissions.
2. On the guest's main thread: the SDK's start in the order of `nn::init::Start`, the modules' constructors, `dm_game_boot()`, `nnMain`.
3. Rewritten `svc` and timer instructions arrive in `runtime/entry.S` and go to `gate_dispatch` (`hle/hle.c`); numbers 0x80 to 0xff are calls the game's
   own code registers. The host's functions run on a stack of the host's (`runtime/hstack.S`): a guest thread's can be 4 KiB.

## Where things are

| Folder | What |
|---|---|
| `hle/` | The system calls (`hle_svc.c`, `hle_thread.c`) and one file a service: files and saves, input, sound, movies, time, fonts, the keyboard, ... |
| `runtime/` | Loading, guest threads, the host stack, crashes, what differs between Darwin and Linux (`plat.h`) |
| `front/` | The Mac's window, game controllers, the command channel. What a front end provides is `front.h`; iOS and Android have their own |
| `media/`, `cloud/` | The movie decoder; the saves in iCloud |
| `*.h` | Shared headers. `config.h` is the list of settings, `hle.h` how a service registers its functions, `game.h` the game's profile |

## Settings

All of them are fields of one value, `dm_config` (`config.h`), read once from the environment; nothing else in the host reads it. The apps fill them from
their settings pages. The useful ones for a run on the Mac:

| Variable | Effect |
|---|---|
| `DM_ROOT`, `DM_SAVE`, `DM_TEMP` | The workspace; where saves and temporary files go |
| `DM_WINDOW=1`, `DM_AUDIO=1` | A window; sound (`DM_AUDIO_MUTE=1`: the sound card is fed silence) |
| `DM_FPS=30`, `DM_RENDER_HEIGHT=720`, `DM_UPSCALE=metalfx` | The player's graphics settings |
| `DM_LANG=zh-Hant` | The game's language |
| `DM_KEYS=A@10+0.2,...` | Presses at given seconds; `T0.5:0.5@15+0.1` a touch, `A@f3600+12` by frame number |
| `DM_CMD=<file>` | Lines added to the file run while the game does: `key`, `wait`, `sleep`, `shot`, `quit` (`front/cmdchan.c`) |
| `DM_NVN_SHOT=600,1500:shots/s%d.png` | Pictures of those frames |
| `DM_PERF_LINE=1` | Frames a second, GPU time and GPU memory in the log every 300 frames |
| `DM_WATCH=60` | Ends the run after that many seconds (exit 142) |
