#!/bin/bash
# The iOS app: ios/run.sh <command>; without one, the list (tools/app.py). Device and signing settings: the first of $DM_LOCAL_ENV, ios/local.env and
# ~/.config/dm-ios/local.env that exists (local.env.example says what they hold); what they leave open is asked of Xcode and the phone connected
cd "$(dirname "$0")" || exit 1
for settings in "${DM_LOCAL_ENV:-}" ./local.env ~/.config/dm-ios/local.env; do
  if [ -f "$settings" ]; then set -a; . "$settings"; set +a; break; fi
done
exec python3 tools/app.py "$@"
