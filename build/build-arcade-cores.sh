#!/bin/sh
# Rebuild every Arcade core with the flags its standalone app shipped with, then stage them.
# Engine flags (-O2, ARM_ASM, HAVE_DYNAREC, DrZ80/ASM, N64 GL2_WAIT_SCALE=4u, PS1 DRC) live in
# each core's Makefile / engine.mk; these make lines select them. Audit 2026-12-10: no core
# was missing a flag vs its standalone build.
# Usage: build/build-arcade-cores.sh [stage]   (stage: copy into build/stage-arcade; never PS1)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
D=$ROOT/.deps
S=$ROOT/build/stage-arcade/Apps/Data/Arcade

(cd $D/arcade-nanoos   && make frontend BUILD=build)
(cd $D/gb-nanoos       && make BUILD=build-arcade -j4)
(cd $D/nes-nanoos      && make BUILD=build-arcade -j4)
(cd $D/snes-nanoos     && make BUILD=build-arcade -j4)
(cd $D/gba-nanoos      && make BUILD=build-arcade -j4)
(cd $D/genesis-nanoos  && make BUILD=build-arcade -j4)
(cd $D/sms-nanoos      && make BUILD=build-arcade -j4)
(cd $D/sms-nanoos      && make BUILD=build-arcade-gg GG=1 -j4)
# N64 (Makefile sets -DGL2_WAIT_SCALE=4u) and PS1 (DRC core) are owned by their agents:
#   (cd $D/n64-mupen-nanoos && make BUILD=build-hud -j4)
#   (cd $D/ps1-gpu-nanoos   && make BUILD=build-arcade DRC=1 -j4)

# Emulator variants (NanoEmu, build/arcade-emu):
#   (cd $D/arcade-nanoos && make frontend BUILD=build-emu CPPFLAGS="-DNANO_EMU_FILES_ADDR=0x0c000000u -DARCADE_TOUCHDBG -DARCADE_EMU_SCRIPT")
#   (cd $D/gb-nanoos   && make BUILD=build-arcade-emu CPPFLAGS=-DNANO_EMU_FILES_ADDR=0x0c000000u -j4)
#   (cd $D/gb-nanoos   && make BUILD=build-arcade-emu-menu CPPFLAGS="-DNANO_EMU_FILES_ADDR=0x0c000000u -DGK_EMU_MENU_MS=6000000u" -j4)
#   (cd $D/snes-nanoos && make BUILD=build-arcade-emu CPPFLAGS=-DNANO_EMU_FILES_ADDR=0x0c000000u -j4)

if [ "$1" = stage ]; then
  cp $D/arcade-nanoos/build/game.bin          $S/game.bin
  cp $D/gb-nanoos/build-arcade/game.bin       $S/GameBoy/game.bin
  cp $D/nes-nanoos/build-arcade/game.bin      $S/NES/game.bin
  cp $D/snes-nanoos/build-arcade/game.bin     $S/SNES/game.bin
  cp $D/gba-nanoos/build-arcade/game.bin      $S/GBA/game.bin
  cp $D/genesis-nanoos/build-arcade/game.bin  $S/Genesis/game.bin
  cp $D/sms-nanoos/build-arcade/game.bin      $S/MasterSystem/game.bin
  cp $D/sms-nanoos/build-arcade-gg/game.bin   $S/GameGear/game.bin
  shasum $S/game.bin $S/*/game.bin
fi
