#!/bin/sh
# Zip the staged, ready-to-copy Apps/ tree into dist/arcade-<version>.zip.
# Stage first: build/build-arcade-cores.sh stage (plus the PS1 and N64 cores, the kernel,
# and the app bundle, as described in README.md).
# Usage: tools/package-release.sh <version>
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
V=${1:?usage: tools/package-release.sh <version>}
STAGE=$ROOT/build/stage-arcade
APP="$STAGE/Apps/NanoOS Arcade.nanoapp"
A=$STAGE/Apps/Data/Arcade
missing=0
for f in "$APP/manifest.napp" "$APP/app.hbapp" "$APP/icon.bin" "$A/kernel.bin" "$A/game.bin" \
         "$A/PS1/game.bin" "$A/N64/game.bin" "$A/SNES/game.bin" "$A/NES/game.bin" "$A/GBA/game.bin" \
         "$A/GameBoy/game.bin" "$A/Genesis/game.bin" "$A/MasterSystem/game.bin" "$A/GameGear/game.bin"; do
  [ -f "$f" ] || { echo "missing: ${f#$STAGE/}" >&2; missing=1; }
done
[ $missing = 0 ] || exit 1
mkdir -p "$ROOT/dist"; OUT=$ROOT/dist/arcade-$V.zip; rm -f "$OUT"
# Only the app bundle and Arcade's own binaries; never settings, logs, saves or games.
(cd "$STAGE" && zip -qr -X "$OUT" "Apps/NanoOS Arcade.nanoapp" \
   Apps/Data/Arcade/kernel.bin Apps/Data/Arcade/game.bin Apps/Data/Arcade/*/game.bin)
unzip -l "$OUT"; shasum -a 256 "$OUT"
