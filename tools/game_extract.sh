#!/bin/bash
# Your game packages → the workspace's ExeFS and RomFS: tools/game_extract.sh <prod.keys> <output folder> <package>...
# Packages: the base game and its update, .nsp or .xci (tools/game_extract/Program.cs has the details). Needs the .NET SDK (brew install dotnet).
set -eu
SOURCE=$(cd "$(dirname "$0")/game_extract" && pwd); BUILT=${DM_ROOT:-$HOME/dm-work}/build/tools/game_extract
export DOTNET_ROOT=${DOTNET_ROOT:-$(brew --prefix dotnet)/libexec}
dotnet build -c Release --nologo -v q "$SOURCE/game_extract.csproj" -o "$BUILT" >&2
exec dotnet "$BUILT/game_extract.dll" "$@"
