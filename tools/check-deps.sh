#!/bin/sh
# Check that everything the Arcade and Arcade Beta builds need from outside git is in place
# before building. Prints each missing input and exits 1 if any is missing.
# Usage: tools/check-deps.sh [nanoapps dir]   (default: $NANOAPPS_DIR, else ../NanoApps)
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
NANOAPPS=${1:-${NANOAPPS_DIR:-$ROOT/../NanoApps}}
missing=0
need() { # path why
  [ -e "$1" ] || { echo "missing: $1  ($2)"; missing=1; }
}

command -v arm-none-eabi-gcc >/dev/null || { echo "missing: arm-none-eabi-gcc  (toolchain)"; missing=1; }
v=$(arm-none-eabi-gcc -dumpversion 2>/dev/null | cut -d. -f1)
[ -n "$v" ] && [ "$v" -lt 14 ] && echo "warning: arm-none-eabi-gcc $v; README asks for 14 or newer"

need "$ROOT/.deps/nano-newlib"                         "run tools/fetch-deps.sh"
need "$ROOT/build/nano-n64/headers"                    "run tools/fetch-deps.sh"
need "$ROOT/.deps/nano-ui/ui_art.h"                    "shared pause-menu art: nano-gamekit/gamekit.h, GBA/Genesis/PS1 src symlinks"
need "$ROOT/.deps/nano-ui/nano_ui.c"                   "GBA, Genesis and PS1 src/nano_ui.c symlinks"
need "$ROOT/.deps/nano-ui/nano_ui.h"                   "GBA, Genesis and PS1 src/nano_ui.h symlinks"
need "$ROOT/experiments/nano-arcade/ps1/native/dispatch.h" "PS1 DRC library (ps1-gpu-nanoos/drc/drc.mk)"
need "$ROOT/experiments/nano-arcade/ps1/native/pack.h"     "PS1 DRC library (ps1-gpu-nanoos/drc/drc.mk)"
for h in core.h video.h battery.h audio/audio.h; do
  need "$ROOT/experiments/nano-arcade/$h"              "PS1 core (ps1/retail includes ../../$h)"
done
need "$ROOT/build/nano-gpsp/src/bios/open_gba_bios.bin" "GBA core: gpSP's open BIOS (bios_data.S)"
need "$ROOT/build/nano-gpsp/src/libretro/"             "GBA core (gba-nanoos/engine/engine.mk)"
need "$ROOT/build/nano-gpsp/src/bios/"                 "GBA core (gba-nanoos/engine/engine.mk)"
need "$NANOAPPS/sdk/hb_app.mk"                         "launcher/ (app.hbapp); pass the NanoApps dir"
need "$NANOAPPS/tools/build_apps.py"                   "mkmanifest.py (manifest.napp)"
need "$NANOAPPS/tools/package_app.py"                  "mkmanifest.py (manifest.napp)"
need "$NANOAPPS/tools/mkapp.py"                        "mkmanifest.py (manifest.napp)"

# Symlinks that point nowhere (paths from another machine, or folders not committed).
find "$ROOT" -path "$ROOT/.git" -prune -o -path "$ROOT/.deps/nano-newlib" -prune -o -type l -print 2>/dev/null |
while read -r l; do [ -e "$l" ] || echo "broken link: ${l#$ROOT/} -> $(readlink "$l")"; done

[ $missing = 0 ] && echo "all build inputs present" || exit 1
