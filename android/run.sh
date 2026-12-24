#!/bin/bash
# The Android app on the phone, over adb: android/run.sh <command>
#   build              make -C android apk: build/<game>/<game>.apk (RELEASE=1: not debuggable)
#   install            install it over the one there; say yes on the phone if it asks. DM_INSTALL_ROOT=1: through the phone's root, which does not ask
#   push-data [what]   copy the game's RomFS and the console's fonts into the app's folder; what: romfs, sysfont (default both). Start the app once first
#   env [file]         give the app a file of DM_ switches, read at launch (env.txt); without a file, none
#   launch [seconds]   start the app, wait (30 s), fetch its log ($DM_ROOT/run/android/boot.txt)
#   log, stop          fetch the log now; stop the app
# DM_GAME: the game (games/<id>/game.json); DM_ROOT: the workspace (default ../work); ANDROID_SERIAL: the phone, when adb lists several
set -eu
cd "$(dirname "$0")"
GAME=${DM_GAME:-manosaba}; ROOT=${DM_ROOT:-$PWD/../work}; PACKAGE=${DM_APK_PACKAGE:-io.github.iceorange_dev.$GAME}
APK=build/$GAME/$GAME.apk; THERE=/sdcard/Android/data/$PACKAGE/files; LOG=$ROOT/run/android/boot.txt; STAGED=/data/local/tmp/dm_app.apk
get() { python3 ../tools/gen_game.py "../games/$GAME/game.json" --get "$1"; }
fetch_log() { mkdir -p "$(dirname "$LOG")"; adb pull "$THERE/boot.txt" "$LOG" > /dev/null; echo "$LOG: $(grep -ac '\[red\]' "$LOG" || true) red lines"; }
case "${1:-}" in
build) make -j10 GAME="$GAME" PKG="$PACKAGE" apk ;;
install)
  if [ "${DM_INSTALL_ROOT:-0}" = 1 ]; then adb push "$APK" $STAGED > /dev/null; adb shell "su -c 'pm install -r $STAGED'; rm -f $STAGED"
  else adb install -r "$APK"; fi ;;
push-data)
  for what in ${2:-romfs sysfont}; do
    folder=$([ "$what" = romfs ] && echo RomFS || echo "$what")
    adb shell "rm -rf $THERE/$folder.new"
    adb push "$ROOT/$(get "workspace.$what")" "$THERE/$folder.new" > /dev/null
    # What adb writes belongs to the shell's user: the app may read it, and nobody else gets into its folder
    adb shell "chmod -R o+rX $THERE/$folder.new && rm -rf $THERE/$folder && mv $THERE/$folder.new $THERE/$folder"
    echo "$what: $(adb shell "find $THERE/$folder -type f | wc -l") files"
  done ;;
env)
  adb shell ": > $THERE/env.txt"
  if [ -n "${2:-}" ]; then adb push "$2" "$THERE/env.txt" > /dev/null; fi
  adb shell "chmod o+r $THERE/env.txt" ;;
launch)
  adb shell "am force-stop $PACKAGE; am start -n $PACKAGE/android.app.NativeActivity" > /dev/null
  sleep "${2:-30}"; fetch_log ;;
log) fetch_log ;;
stop) adb shell "am force-stop $PACKAGE" ;;
*) sed -n '2,10p' run.sh; exit 2 ;;
esac
