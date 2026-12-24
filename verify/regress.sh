#!/bin/bash
# Checks the rewritten modules against the originals: verify/regress.sh [--fuzz] [product folder]   (default: the profile's workspace.product)
# Per module the structure (structck.py) and every site (equiv.py), with --fuzz also whole functions (fnfuzz.py); then the host's own gate, entry.S,
# with every row of gates.tsv (gatefn/). The last line is REGRESS OK or REGRESS FAIL (exit code 1). DM_ROOT: the workspace; DM_PY: its Python.
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd); ROOT=${DM_ROOT:-$HOME/dm-work}
get() { python3 "$REPO/tools/gen_game.py" "$REPO/games/${DM_GAME:-manosaba}/game.json" --get "$1"; }
PY=${DM_PY:-$ROOT/build/cache/dm/venv/bin/python}
CHECKS="structck equiv"; [ "${1:-}" = --fuzz ] && { CHECKS="$CHECKS fnfuzz"; shift; }
OUT=${1:-$ROOT/$(get workspace.product)}
failed=0
for module in $(get modules); do
  for check in $CHECKS; do "$PY" -I "$REPO/verify/$check.py" "$OUT" "$module" "$ROOT/$(get workspace.exefs)/$module" || failed=1; done
done
bench=$(mktemp -d); trap 'rm -rf "$bench"' EXIT
cc -O1 -I "$REPO/host" -o "$bench/gate_test" "$REPO"/verify/gatefn/gate_t{est.c,ramp.S} "$REPO"/host/runtime/{entry.S,hstack.S,hstack.c} &&
  "$bench/gate_test" "$OUT"/*.gates.tsv || failed=1
[ $failed = 0 ] && echo "REGRESS OK $OUT" || echo "REGRESS FAIL $OUT"
exit $failed
