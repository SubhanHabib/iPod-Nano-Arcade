#!/bin/sh
# Stage a ready-to-copy Apps/ tree for one app from what is already built:
#   stable: build/stage-stable/Apps/{NanoOS Arcade.nanoapp, Data/Arcade}          (7 consoles)
#   beta:   build/stage-beta/Apps/{NanoOS Arcade Beta.nanoapp, Data/ArcadeBeta}   (all 9)
# Builds first (see README.md): the front end, kernel, launcher and every core for that app.
# The icon (.deps/arcade-nanoos/tools/icon-home.png: the round home-screen icon mkicon.py made) and manifest are made
# here, with the NanoApps tools (Pillow and pyelftools needed).
# Usage: tools/stage.sh stable|beta [nanoapps dir]   (default: $NANOAPPS_DIR, else ../NanoApps)
# Then:  tools/package-release.sh <version> stable|beta
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=$ROOT/.deps
MODE=${1:-}
NANOAPPS=${2:-${NANOAPPS_DIR:-$ROOT/../NanoApps}}
PY=${PYTHON:-python3}
case "$MODE" in
  stable) FE=build-lite; L=build-stable; APPDIR="NanoOS Arcade.nanoapp"; DATA=Arcade
          ID=nanoosarcade; LABEL=Arcade ;;
  beta)   FE=build-beta; L=build-beta; APPDIR="NanoOS Arcade Beta.nanoapp"; DATA=ArcadeBeta
          ID=nanoosarcadebeta; LABEL="Arcade Beta" ;;
  *) echo "usage: tools/stage.sh stable|beta [nanoapps dir]" >&2; exit 1 ;;
esac
STAGE=$ROOT/build/stage-$MODE
APP="$STAGE/Apps/$APPDIR"
A=$STAGE/Apps/Data/$DATA
rm -rf "$STAGE"; mkdir -p "$APP" "$A"

cp "$D/arcade-nanoos/$FE/game.bin" "$A/game.bin"
cp "$D/NanoOS/build/kernel.bin" "$A/kernel.bin"
core() { mkdir -p "$A/$1"; cp "$2" "$A/$1/game.bin"; }
core GameBoy      "$D/gb-nanoos/build-arcade/game.bin"
core NES          "$D/nes-nanoos/build-arcade/game.bin"
core SNES         "$D/snes-nanoos/build-arcade/game.bin"
core GBA          "$D/gba-nanoos/build-arcade/game.bin"
core Genesis      "$D/genesis-nanoos/build-arcade/game.bin"
core MasterSystem "$D/sms-nanoos/build-arcade/game.bin"
core GameGear     "$D/sms-nanoos/build-arcade-gg/game.bin"
if [ "$MODE" = beta ]; then
  core PS1 "$D/ps1-gpu-nanoos/build-arcade/game.bin"
  core N64 "$D/n64-mupen-nanoos/build-arcade/game.bin"
fi

cp "$ROOT/launcher/$L/nanoosarcade.hbapp" "$APP/app.hbapp"
"$PY" "$ROOT/tools/png2icon.py" "$NANOAPPS" "$D/arcade-nanoos/tools/icon-home.png" "$APP/icon.bin" >/dev/null
"$PY" "$D/arcade-nanoos/tools/mkmanifest.py" "$NANOAPPS" "$APP" "$ID" "$LABEL"
(cd "$STAGE" && find Apps -type f | sort | while read -r f; do shasum "$f"; done)
