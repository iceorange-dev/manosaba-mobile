# Setup: from your console to your device

Run every command in the repository's folder, in one shell. `DM_ROOT` is the folder for all that is not source: dump, builds, runs.

## 1. The Mac

Apple silicon, macOS 26, Xcode signed in with an Apple account, Homebrew, Python 3.14 or later.

```sh
export DM_ROOT=~/dm-work
export PY=$DM_ROOT/build/cache/dm/venv/bin/python DOTNET_ROOT=$(brew --prefix)/opt/dotnet/libexec
xcodebuild -downloadComponent MetalToolchain
brew install dotnet spirv-cross xcodegen
python3 -m venv $DM_ROOT/build/cache/dm/venv
$PY -m pip install -r tools/requirements.txt
$PY -m pip install --no-deps -r engines/unity/requirements.txt
dotnet build -c Release gfx/tools/dmsh_xlate/dmsh_xlate.csproj -o $DM_ROOT/build/gfx/dmsh_xlate
```

## 2. The dump

On the console, Lockpick_RCM gives `prod.keys`. In nxdumptool, dump as NSP the game and its update, with `tik: remove console specific data` on and
`nca/tik: remove titlekey crypto` off, and the RomFS of the system data titles 0100000000000810 to 0100000000000814.

```sh
tools/game_extract.sh <prod.keys> $DM_ROOT/data/switch/manosaba-2.0.4b <base.nsp> <update.nsp>
```

Then put the titles' `*.bfttf` files into `$DM_ROOT/data/switch/sysfont`, and a 1024×1024 PNG for the app's icon at
`$DM_ROOT/data/manosaba/AppIcon1024.png`. Keep keys, dump and saves in a private backup: git refuses them, and nothing here can make them again.

## 3. The code and the shaders

```sh
tools/build_product.sh && verify/regress.sh --fuzz        # ends with REGRESS OK
D=$DM_ROOT/data/switch/manosaba-2.0.4b
$PY engines/unity/shader_extract.py $D/RomFS/Data $D/ExeFS/main $DM_ROOT/shextract
DM_GAME=manosaba IOSOUT=$DM_ROOT/build/ios/dmsh_b $PY gfx/tools/dmsh_build.py $DM_ROOT/shextract $DM_ROOT/build/cache/metal_shader_cache
```

All 2,740 shaders end as `ok`. A `[red]` line about the lock file means that your tools are newer than the ones recorded: run `gfx/tools/dmsh_chain.py
--update-lock`, then `gfx/tools/dmsh_chain.py --header`, then the build again.

## 4. Play on the Mac

```sh
make -C host dmhost && mkdir -p $DM_ROOT/run/save $DM_ROOT/run/temp
DM_WINDOW=1 DM_AUDIO=1 host/dmhost
```

## 5. Play on an iPhone or iPad

```sh
ios/run.sh build && ios/run.sh install && ios/run.sh push-data && ios/run.sh launch
```

- The first time, trust the developer on the device: Settings → General → VPN & Device Management.
- A free account's signature lasts 7 days, and the app does not warn: `ios/run.sh resign` renews it.
- `ios/run.sh ipa` makes an unsigned IPA for a signer of your choice. Use one that keeps the increased memory limit, as AltStore 2.2 does; long
  sessions need it. The IPA holds the game's code: it is for your own devices.
- `ios/local.env.example` lists the settings for another team, device or bundle ID.
- On the device: three fingers open the settings; `Documents/save` holds the saves, `Documents/boot.txt` the log.

## 6. Play on Android

```sh
brew install openjdk@21 && brew install --cask android-ndk android-platform-tools android-commandlinetools
JAVA_HOME=$(brew --prefix openjdk@21) sdkmanager --sdk_root=$(brew --prefix)/share/android-commandlinetools "build-tools;35.0.1" "platforms;android-35"
DM_TARGET=android tools/build_product.sh $DM_ROOT/build/android/manosaba.b301
DM_GAME=manosaba $PY gfx/tools/dmsh_vk.py $DM_ROOT/shextract $DM_ROOT/build/android/manosaba.dmvk
android/run.sh build && android/run.sh install && android/run.sh launch && android/run.sh push-data && android/run.sh launch
```

The first launch makes the folder the data goes to. The app's key is made with the first APK, at `~/.config/dm-android/apk-key.pem`: keep it, as an
app signed by another key replaces this one only after an uninstall, which deletes the saves.
