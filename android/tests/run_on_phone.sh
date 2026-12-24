#!/bin/sh
# run_on_phone.sh <adb serial> "<data files>" <test>... (make run-tests): runs build/tests/<test> in /data/local/tmp/dm_tests on the phone; a test passes
# when it exits 0
SERIAL=$1; DATA=$2; shift 2; D=/data/local/tmp/dm_tests; bad=0
[ -n "$SERIAL" ] || { echo "run_on_phone.sh: no phone (adb devices lists none)"; exit 2; }
A() { adb -s "$SERIAL" "$@" < /dev/null; }
A shell "mkdir -p $D" || exit 2
for f in $DATA; do A push "$f" "$D/" > /dev/null || exit 2; done
for t in "$@"; do
  A push "build/tests/$t" "$D/$t" > /dev/null || { bad=1; continue; }
  out=$(A shell "cd $D && chmod 755 $t && ./$t; echo rc=\$?" 2>&1 | tr -d '\r')
  case $out in *rc=0) echo "$t: $(echo "$out" | tail -2 | head -1)" ;; *) echo "$out"; echo "$t: FAILED"; bad=1 ;; esac
done
exit $bad
