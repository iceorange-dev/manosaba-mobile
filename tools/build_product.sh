#!/bin/bash
# Rewrites the game's modules for the host (tools/patch_nso.py): tools/build_product.sh [output folder]   (default: the profile's workspace.product)
# DM_GAME: the game (games/<id>/game.json); DM_ROOT: the workspace; DM_PY: its Python; DM_TARGET=android: for the Android host
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd); ROOT=${DM_ROOT:-$HOME/dm-work}; GAME=$REPO/games/${DM_GAME:-manosaba}
get() { python3 "$REPO/tools/gen_game.py" "$GAME/game.json" --get "$1"; }
OUT=${1:-$ROOT/$(get workspace.product)}
for module in $(get modules); do
  "${DM_PY:-$ROOT/build/cache/dm/venv/bin/python}" "$REPO/tools/patch_nso.py" "$ROOT/$(get workspace.exefs)/$module" "$OUT" "$module" \
    --rules "$GAME/rules.py" --target "${DM_TARGET:-apple}"
done
echo "product: $OUT"
