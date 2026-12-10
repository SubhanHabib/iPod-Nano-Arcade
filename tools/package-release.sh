#!/bin/sh
# Zip the staged, ready-to-copy Apps/ tree into dist/arcade-<version>.zip.
# Stage first: build/build-arcade-cores.sh stage (plus the PS1 and N64 cores, the kernel,
# and the app bundle, as described in README.md).
# Usage: tools/package-release.sh <version> [lite]
#   lite: no PS1 or N64. Build its front end first:
#   (cd .deps/arcade-nanoos && make frontend BUILD=build-lite EXTRA_CFLAGS=-DARCADE_HIDE_EXPERIMENTAL)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
V=${1:?usage: tools/package-release.sh <version> [lite]}
LITE=${2:-}
STAGE=$ROOT/build/stage-arcade
APP="$STAGE/Apps/NanoOS Arcade.nanoapp"
A=$STAGE/Apps/Data/Arcade
CORES="SNES NES GBA GameBoy Genesis MasterSystem GameGear"
if [ "$LITE" = lite ]; then
  FRONT=$ROOT/.deps/arcade-nanoos/build-lite/game.bin; SUFFIX=-lite
elif [ -z "$LITE" ]; then
  FRONT=$A/game.bin; SUFFIX=; CORES="PS1 N64 $CORES"
else
  echo "usage: tools/package-release.sh <version> [lite]" >&2; exit 1
fi
missing=0
for f in "$APP/manifest.napp" "$APP/app.hbapp" "$APP/icon.bin" "$A/kernel.bin" "$FRONT"; do
  [ -f "$f" ] || { echo "missing: $f" >&2; missing=1; }
done
for c in $CORES; do [ -f "$A/$c/game.bin" ] || { echo "missing: Apps/Data/Arcade/$c/game.bin" >&2; missing=1; }; done
[ $missing = 0 ] || exit 1
# Only the app bundle and Arcade's own binaries; never settings, logs, saves or games.
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/Apps/Data/Arcade"
cp -R "$APP" "$TMP/Apps/"
rm -f "$TMP/Apps/NanoOS Arcade.nanoapp/"*.prev-*
cp "$A/kernel.bin" "$TMP/Apps/Data/Arcade/"; cp "$FRONT" "$TMP/Apps/Data/Arcade/game.bin"
for c in $CORES; do mkdir -p "$TMP/Apps/Data/Arcade/$c"; cp "$A/$c/game.bin" "$TMP/Apps/Data/Arcade/$c/"; done
mkdir -p "$ROOT/dist"; OUT=$ROOT/dist/arcade-$V$SUFFIX.zip; rm -f "$OUT"
(cd "$TMP" && zip -qr -X "$OUT" Apps)
unzip -l "$OUT"; shasum -a 256 "$OUT"
