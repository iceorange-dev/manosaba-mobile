# ios — the iPhone and iPad app

The app is the host (`host/`, `gfx/`) with a thin shell of its own (`Sources/`): it finds the game data, starts the host, and passes on touches, game
controllers and the app's coming and going. The rewritten game code is part of the app's executable (iOS runs signed code only) and the translated shaders
are packed with it; the RomFS is not: you copy your own dump onto the device.

It needs iOS 18, an A14 or M1 or newer, Xcode with an Apple account, and `xcodegen` (Homebrew).

## Build and install

Copy `local.env.example` to `local.env` (not in git). Everything in it is optional: without a team, a device or a bundle ID the script takes Xcode's
account, the one phone connected by cable and `dm.<game>.<team>`; `DM_FREE_ACCOUNT=1` is for a free account.

```sh
export DM_ROOT=~/dm-work
ios/run.sh build && ios/run.sh install && ios/run.sh push-data && ios/run.sh launch
ios/run.sh ipa          # unsigned, to sign yourself: $DM_ROOT/run/ios/<game>.ipa
```

`ios/tools/app.py` lists every command and switch at its top: a new signature without a build (`resign`), the Simulator, a judged trip to the background.
The build takes the host's sources from `host/Makefile`, and the product, the shaders and the icon from the workspace ([PORTING.md](../PORTING.md)).

A **free account** cannot sign iCloud, extended addressing or sustained execution, so the build leaves them out. It does sign the increased memory limit,
which matters: about 6.1 GB instead of 3.4 on an iPhone 17 Pro, and long sessions need more than 3.4. Its signature lasts 7 days (`resign`); the app does
not warn before it ends.

The **unsigned IPA** carries that one entitlement in an ad hoc signature, because AltStore turns on the App ID's features from it. Read on 2026-10-27, by
others unless said: Xcode with a free team keeps the limit (measured here); AltStore 2.2 and later keep it; SideStore with a free Apple ID drops it unless
the App ID's capability is turned on once; LiveContainer runs an app with its own entitlements; zsign signers follow the profile you import; for Sideloadly
the sources disagree. The IPA holds the game's code: it is for your own devices.

## On the device

- **Game data**: `Documents/RomFS` and `Documents/sysfont` (the Files app), or where `push-data` puts them. The app checks the RomFS at start and says
  what is missing.
- **Saves**: `Documents/save`. With iCloud entitlements they are kept in step with iCloud; what a sync replaces is kept beside them, three copies.
- **Settings** (the Settings app, or a tap with three fingers in the game): frame rate 60 or 30, held at 30 when the phone is hot or in Low Power Mode,
  render resolution, MetalFX upscaling, the frame rate line, the log on the screen.
- **Logs**: `Documents/boot.txt`, the session before in `boot.previous.txt`. Touch and hold the app's icon → Export Diagnostics shares both.
- **Switches** for a test: lines `NAME=value` in `Documents/env.txt` ([host/README.md](../host/README.md#settings)).

## Files

| File | What |
|---|---|
| `Sources/main.m` | The app and its scene: log, settings, game data, the host's start |
| `Sources/front_ios.m` | The host's front end: the picture and its touches, the settings panel, the keyboard, the lifecycle |
| `Sources/log_overlay.m`, `Sources/diag_export.m` | The log and frame rate on the screen; the export |
| `Settings.bundle`, `project.yml` | The Settings page; the Xcode project (xcodegen) |
| `run.sh`, `tools/` | `app.py` the commands, `bundle.py` what goes into the app, `signing.py`, `phone.py`, `shaders.py`, `lifecycle.py` |
