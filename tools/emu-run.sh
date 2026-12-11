#!/bin/bash
# Run Arcade (stable or beta) in NanoEmu without the iPod snapshot or disk.
#
# NanoOS boots bare-metal in the nano7 machine: the emulator build of the kernel is loaded at
# 0x08000000 and started there with a stub boot ROM, and every file (front end, cores, games,
# settings.bin) comes from a table in RAM at 0x0c000000 (tools/emu-files.py). The kernel finds
# the front end already staged, the way the Arcade launcher leaves it on the iPod, so it starts
# with the splash and goes straight to the front end. See README.md "Testing in NanoEmu".
#
# Usage: tools/emu-run.sh stable|beta [options]
#   --build        build the emulator variants first (needs the normal toolchain, see README):
#                    kernel     build/emu-<mode>/kernel-src (a copy of .deps/NanoOS; its build/ is not touched)
#                    front end  .deps/arcade-nanoos/build-emu-lite | build-emu-beta
#                    cores      .deps/<core>/build-emu-arcade (+ sms build-emu-arcade-gg)
#                  PS1 and N64 (beta) are never built here; they are used if
#                  .deps/{ps1-gpu,n64-mupen}-nanoos/build-emu-arcade/game.bin exist.
#   --menu-test    Game Boy core that opens the pause menu after 6 s and taps through it
#                  (gamekit GK_EMU_MENU_MS + GK_EMU_TAPS, build-emu-menu; built with --build)
#   --games DIR    games, laid out like the iPod's /Data (DIR/GameBoy/Games/00/cart.bin, ...)
#   --selftest     add a tiny generated Game Boy test cartridge ("EMUTEST": a 32 KiB ROM that
#                  loops forever, made here; no game data) so a launch can be tested with no games
#   --script FILE  front end touch script (copied to emu-script.txt): lines "seq ms x y hold_ms [dy]",
#                  portrait pixels; seq 1 = the first front end run, 3 = after the first game returns
#   --window       show the screen in a window (SDL; H = Home, mouse = touch, which NanoOS ignores here)
#   --steps "..."  tools/emu-drive.py steps (default headless: "w:2 s:start w:8 s:library q");
#                  screenshots go to build/emu-<mode>/shots/
#   --qemu PATH    qemu-system-arm with the nano7 machine
#                  (default: ../arcade-incoming/emulator/dist/NanoEmu.app/Contents/MacOS/qemu-system-arm)
# Examples:
#   tools/emu-run.sh stable --build --selftest --window
#   tools/emu-run.sh stable --selftest --script my-taps.txt --steps "w:9 s:game w:3 k:h w:3 s:back q"
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=$ROOT/.deps
MODE=${1:-}
case "$MODE" in
  stable) DATA=Arcade;     FE=build-emu-lite; FEFLAGS=(EXTRA_CFLAGS="-DARCADE_HIDE_EXPERIMENTAL -DARCADE_EMU_SCRIPT") ;;
  beta)   DATA=ArcadeBeta; FE=build-emu-beta; FEFLAGS=(ARCADE_DATA=ArcadeBeta EXTRA_CFLAGS=-DARCADE_EMU_SCRIPT) ;;
  *) sed -n '2,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 1 ;;
esac
shift
BUILD=0 MENU=0 SELFTEST=0 WINDOW=0 GAMES="" SCRIPT="" STEPS=""
QEMU=${QEMU:-$ROOT/../arcade-incoming/emulator/dist/NanoEmu.app/Contents/MacOS/qemu-system-arm}
while [ $# -gt 0 ]; do
  case "$1" in
    --build) BUILD=1 ;;
    --menu-test) MENU=1 ;;
    --selftest) SELFTEST=1 ;;
    --window) WINDOW=1 ;;
    --games) GAMES=$(cd "$2" && pwd); shift ;;
    --script) SCRIPT=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); shift ;;
    --steps) STEPS=$2; shift ;;
    --qemu) QEMU=$2; shift ;;
    *) echo "emu-run: unknown option $1" >&2; exit 1 ;;
  esac
  shift
done
PY=${PYTHON:-python3}
OUT=$ROOT/build/emu-$MODE
EMU_FILES=-DNANO_EMU_FILES_ADDR=0x0c000000u
mkdir -p "$OUT"

if [ $BUILD = 1 ]; then
  rsync -a --delete --exclude build "$D/NanoOS/" "$OUT/kernel-src/"
  make -C "$OUT/kernel-src" -j8 KERNEL_DEFS="-DNANOOS_GAME_PROFILE -DNANOOS_EMU_FILES=0x0c000000u" >/dev/null
  (cd "$D/arcade-nanoos" && make frontend BUILD=$FE "${FEFLAGS[@]}" CPPFLAGS=$EMU_FILES -j8 >/dev/null)
  for c in gb nes snes gba genesis; do
    (cd "$D/$c-nanoos" && make BUILD=build-emu-arcade CPPFLAGS=$EMU_FILES -j8 >/dev/null)
  done
  (cd "$D/sms-nanoos" && make EMU=1 BUILD=build-emu-arcade -j8 >/dev/null)
  (cd "$D/sms-nanoos" && make EMU=1 GG=1 BUILD=build-emu-arcade-gg -j8 >/dev/null)
  if [ $MENU = 1 ]; then   # GK_EMU_MENU_MS is compared with usec(): the value is in microseconds
    (cd "$D/gb-nanoos" && make BUILD=build-emu-menu CPPFLAGS="$EMU_FILES -DGK_EMU_MENU_MS=6000000u -DGK_EMU_TAPS" -j8 >/dev/null)
  fi
fi

# the disk, as a folder: build/emu-<mode>/root/{Apps/Data/<DATA>, Data}
R=$OUT/root
rm -rf "$R"; mkdir -p "$R/Apps/Data/$DATA"
A=$R/Apps/Data/$DATA
need() { [ -f "$1" ] || { echo "emu-run: missing $1 (run with --build)" >&2; exit 1; }; }
need "$OUT/kernel-src/build/kernel.bin"
need "$D/arcade-nanoos/$FE/game.bin"
cp "$D/arcade-nanoos/$FE/game.bin" "$A/game.bin"
core() { if [ -f "$2" ]; then mkdir -p "$A/$1"; cp "$2" "$A/$1/game.bin"; else echo "emu-run: no $2, $1 left out" >&2; fi; }
if [ $MENU = 1 ]; then core GameBoy "$D/gb-nanoos/build-emu-menu/game.bin"
else core GameBoy "$D/gb-nanoos/build-emu-arcade/game.bin"; fi
core NES          "$D/nes-nanoos/build-emu-arcade/game.bin"
core SNES         "$D/snes-nanoos/build-emu-arcade/game.bin"
core GBA          "$D/gba-nanoos/build-emu-arcade/game.bin"
core Genesis      "$D/genesis-nanoos/build-emu-arcade/game.bin"
core MasterSystem "$D/sms-nanoos/build-emu-arcade/game.bin"
core GameGear     "$D/sms-nanoos/build-emu-arcade-gg/game.bin"
if [ "$MODE" = beta ]; then
  for c in PS1:ps1-gpu-nanoos N64:n64-mupen-nanoos; do
    f=$D/${c#*:}/build-emu-arcade/game.bin
    if [ -f "$f" ]; then core "${c%%:*}" "$f"; fi
  done
fi
[ -n "$SCRIPT" ] && cp "$SCRIPT" "$A/emu-script.txt"
mkdir -p "$R/Data"
[ -n "$GAMES" ] && cp -R "$GAMES/." "$R/Data/"
if [ $SELFTEST = 1 ]; then
  "$PY" - "$R/Data/GameBoy/Games/31/cart.bin" <<'EOF'
import os, sys
rom = bytearray(32768)                      # ROM only, no mapper, no RAM
rom[0x100:0x104] = bytes([0x00, 0xc3, 0x50, 0x01])   # nop; jp 0x0150
rom[0x134:0x13c] = b'EMUTEST\0'
rom[0x150:0x152] = bytes([0x18, 0xfe])      # jr -2: loop forever
c = 0
for i in range(0x134, 0x14d):
    c = (c - rom[i] - 1) & 0xff
rom[0x14d] = c                              # header checksum
os.makedirs(os.path.dirname(sys.argv[1]), exist_ok=True)
open(sys.argv[1], 'wb').write(rom)
EOF
fi
"$PY" "$ROOT/tools/emu-files.py" "$R" -o "$OUT/files" --frontend "/Apps/Data/$DATA/game.bin"

# boot: stub boot ROM, the kernel at 0x08000000, the file table, the handoff and the staged front end
LA=(); while read -r l; do LA+=(-device "$l"); done < "$OUT/files/load-args"
[ -x "$QEMU" ] || { echo "emu-run: no qemu at $QEMU (--qemu)" >&2; exit 1; }
SOCK=$OUT/qmp.sock
rm -rf "$SOCK" "$OUT/state" "$OUT/screens"; mkdir -p "$OUT/shots" "$OUT/state" "$OUT/screens"
M="nano7,bootrom=/dev/null,entry=0x08000000,extra-dram=2,state-dir=$OUT/state,screens-dir=$OUT/screens"
DISP=(-display none)
[ $WINDOW = 1 ] && DISP=(-display sdl,show-cursor=on)
"$QEMU" -M "$M" -device loader,file="$OUT/kernel-src/build/kernel.bin",addr=0x08000000,force-raw=on \
  "${LA[@]}" "${DISP[@]}" -serial none -monitor none -qmp "unix:$SOCK,server,nowait" 2>"$OUT/qemu.log" &
QPID=$!
trap 'kill $QPID 2>/dev/null || true' INT TERM
echo "emu-run: $MODE, QEMU pid $QPID, QMP $SOCK, log $OUT/qemu.log"
if [ -z "$STEPS" ] && [ $WINDOW = 0 ]; then STEPS="w:2 s:start w:8 s:library q"; fi
if [ -n "$STEPS" ]; then
  # shellcheck disable=SC2086
  "$PY" "$ROOT/tools/emu-drive.py" "$SOCK" "$OUT/shots/$MODE" $STEPS
fi
wait $QPID || true
grep -E "fault|abort|undefined instruction" "$OUT/qemu.log" | head -5 || true
