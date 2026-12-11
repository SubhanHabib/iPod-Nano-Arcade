#!/bin/sh
# Zip a staged, ready-to-copy Apps/ tree. Two apps that install side by side:
#   stable: "Arcade" (hb.nanoosarcade), Apps/NanoOS Arcade.nanoapp + Apps/Data/Arcade,
#           no PS1 or N64                                  -> dist/arcade-<version>.zip
#   beta:   "Arcade Beta" (hb.nanoosarcadebeta), Apps/NanoOS Arcade Beta.nanoapp +
#           Apps/Data/ArcadeBeta, all nine consoles          -> dist/arcade-beta-<version>.zip
# Both read games from the same /Data/<console> folders; each keeps its own settings.bin
# (its launcher makes it on the first start).
# Stage first with tools/stage.sh stable|beta (after the builds below; tools/check-deps.sh
# lists the inputs that live outside git): build/stage-stable and build/stage-beta.
#   front ends: (cd .deps/arcade-nanoos && make frontend BUILD=build-lite EXTRA_CFLAGS=-DARCADE_HIDE_EXPERIMENTAL)
#               (cd .deps/arcade-nanoos && make frontend BUILD=build-beta ARCADE_DATA=ArcadeBeta)
#   launchers:  (cd launcher && make BUILD=build-stable NANOAPPS_DIR=<nanoapps>)
#               (cd launcher && make BUILD=build-beta ARCADE_DATA=ArcadeBeta ARCADE_NAME="Arcade Beta" NANOAPPS_DIR=<nanoapps>)
#   manifests:  .deps/arcade-nanoos/tools/mkmanifest.py <nanoapps> <bundle> nanoosarcade Arcade
#               .deps/arcade-nanoos/tools/mkmanifest.py <nanoapps> <bundle> nanoosarcadebeta "Arcade Beta"
# Usage: tools/package-release.sh <version> stable|beta
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
USAGE="usage: tools/package-release.sh <version> stable|beta"
V=${1:?$USAGE}
MODE=${2:-}
CORES="SNES NES GBA GameBoy Genesis MasterSystem GameGear"
case "$MODE" in
  stable) STAGE=$ROOT/build/stage-stable; APPDIR="NanoOS Arcade.nanoapp"; DATA=Arcade; OUT=arcade-$V.zip ;;
  beta)   STAGE=$ROOT/build/stage-beta; APPDIR="NanoOS Arcade Beta.nanoapp"; DATA=ArcadeBeta; OUT=arcade-beta-$V.zip
          CORES="PS1 N64 $CORES" ;;
  *) echo "$USAGE" >&2; exit 1 ;;
esac
APP="$STAGE/Apps/$APPDIR"
A=$STAGE/Apps/Data/$DATA
missing=0
for f in "$APP/manifest.napp" "$APP/app.hbapp" "$APP/icon.bin" "$A/kernel.bin" "$A/game.bin"; do
  [ -f "$f" ] || { echo "missing: $f" >&2; missing=1; }
done
for c in $CORES; do [ -f "$A/$c/game.bin" ] || { echo "missing: Apps/Data/$DATA/$c/game.bin" >&2; missing=1; }; done
[ $missing = 0 ] || exit 1
# Only the app bundle and the app's own binaries; never settings, logs, saves or games.
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/Apps/$APPDIR" "$TMP/Apps/Data/$DATA"
for f in manifest.napp app.hbapp icon.bin; do cp "$APP/$f" "$TMP/Apps/$APPDIR/"; done
cp "$A/kernel.bin" "$A/game.bin" "$TMP/Apps/Data/$DATA/"
for c in $CORES; do mkdir -p "$TMP/Apps/Data/$DATA/$c"; cp "$A/$c/game.bin" "$TMP/Apps/Data/$DATA/$c/"; done
mkdir -p "$ROOT/dist"; OUT=$ROOT/dist/$OUT; rm -f "$OUT"
(cd "$TMP" && zip -qr -X "$OUT" Apps)
unzip -l "$OUT"; shasum -a 256 "$OUT"
