#!/bin/bash
# Synthetic test for stale compiled code in the PS1 dynarec (no game data).
#   experiments/nano-arcade/ps1/smc-test/run.sh [CORE_GAME_BIN]
# Builds two test discs from smc.s (serial SCUS_941.94, which gets Gran Turismo's per-game
# hack, and SLPS_999.99, which gets none), runs each in NanoEmu and prints the results:
#   1 CPU store over compiled code         2 $sp-based store over compiled code
#   3 store in a taken branch's delay slot  4 OT clear DMA (ch 6) over compiled code
#   5 missed write, caught when an interrupt returns into the block
#   6 reserved instruction still reaches the game's exception handler
# With the default nosmccheck, 1-3 are expected to fail on the plain serial.
# Needs: tools/emu-run.sh beta --build run once (emulator kernel + front end), the PS1 core
# built with  make DRC=1 BUILD=build-emu-arcade CPPFLAGS=-DNANO_EMU_FILES_ADDR=0x0c000000u
# in .deps/ps1-gpu-nanoos (KERNEL=, FRONTEND=, QEMU=, SOCK_DIR= override the paths), and Homebrew LLVM (llvm-mc, llvm-objcopy) for the mipsel test program.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$H/../../../.." && pwd)
CORE=${1:-$ROOT/.deps/ps1-gpu-nanoos/build-emu-arcade/game.bin}
LLVM=${LLVM:-/opt/homebrew/opt/llvm/bin}
KERNEL=${KERNEL:-$ROOT/build/emu-beta/kernel-src/build/kernel.bin}
FRONTEND=${FRONTEND:-$ROOT/.deps/arcade-nanoos/build-emu-beta/game.bin}
QEMU=${QEMU:-$ROOT/../arcade-incoming/emulator/dist/NanoEmu.app/Contents/MacOS/qemu-system-arm}
OUT=$ROOT/build/smc-test
mkdir -p "$OUT"
"$LLVM/llvm-mc" -triple=mipsel-unknown-none -mcpu=mips1 -filetype=obj "$H/smc.s" -o "$OUT/smc.o"
"$LLVM/llvm-objcopy" -O binary -j .text "$OUT/smc.o" "$OUT/smc.text"
printf '1 2500 185 100 120\n1 6000 120 110 120\n' > "$OUT/script.txt"   # PS1 card, first game
for serial in SCUS_941.94 SLPS_999.99; do
  python3 "$H/mkdisc.py" "$OUT/smc.text" "$serial" "$OUT/disc" >/dev/null
  R=$OUT/root; A=$R/Apps/Data/ArcadeBeta
  rm -rf "$R" "$OUT/state" "$OUT/screens"; mkdir -p "$A/PS1" "$R/Data/PS1/smc" "$OUT/state" "$OUT/screens"
  cp "$FRONTEND" "$A/game.bin"
  cp "$CORE" "$A/PS1/game.bin"
  cp "$OUT/script.txt" "$A/emu-script.txt"
  cp "$OUT/disc/smc.bin" "$OUT/disc/smc.cue" "$R/Data/PS1/smc/"
  python3 "$ROOT/tools/emu-files.py" "$R" -o "$OUT/files" --frontend /Apps/Data/ArcadeBeta/game.bin >/dev/null
  LA=(); while read -r l; do LA+=(-device "$l"); done < "$OUT/files/load-args"
  SOCK=${SOCK_DIR:-/tmp}/smc-test-$$.sock; rm -f "$SOCK"   # unix socket paths are short
  "$QEMU" -M "nano7,bootrom=/dev/null,entry=0x08000000,extra-dram=2,state-dir=$OUT/state,screens-dir=$OUT/screens" \
    -device loader,file="$KERNEL",addr=0x08000000,force-raw=on \
    "${LA[@]}" -display none -serial none -monitor none -qmp "unix:$SOCK,server,nowait" 2>"$OUT/qemu.log" &
  QPID=$!
  python3 "$ROOT/tools/emu-drive.py" "$SOCK" "$OUT/shot-$serial" w:6 w:20 s:game >/dev/null || true
  echo "== $serial"
  python3 "$H/qmpdump.py" "$SOCK" "$OUT/report-$serial.txt" | grep -E "^(RAMBASE|bars)" || true
  wait $QPID || true
  strings -n 3 "$OUT/report-$serial.txt" | grep -E "using hack|ndrc:" || true
done
