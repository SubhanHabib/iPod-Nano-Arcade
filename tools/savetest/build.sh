#!/bin/sh
# Builds what tools/savetest/run.py needs: the stand-in front end, the NanoEmu kernel and the
# NanoEmu build of each core. PS1 and N64 need their engine libraries first (docs/BUILDING.md).
set -e
cd "$(dirname "$0")/../.."
D=$PWD/.deps; EMU=-DNANO_EMU_FILES_ADDR=0x0c000000u
mkdir -p build/emu-stable
rsync -a --delete --exclude build "$D/NanoOS/" build/emu-stable/kernel-src/
make -s -C build/emu-stable/kernel-src -j8 KERNEL_DEFS="-DNANOOS_GAME_PROFILE -DNANOOS_EMU_FILES=0x0c000000u" >/dev/null
make -s -C tools/savetest/fe BUILD=build CPPFLAGS=$EMU >/dev/null
python3 "$D/arcade-nanoos/tools/frontend.py" tools/savetest/fe/build/game.bin
for c in gb nes snes gba genesis; do make -s -C "$D/$c-nanoos" BUILD=build-emu-saves CPPFLAGS=$EMU -j8 >/dev/null; done
make -s -C "$D/sms-nanoos" EMU=1 BUILD=build-emu-saves -j8 >/dev/null
make -s -C "$D/sms-nanoos" EMU=1 GG=1 BUILD=build-emu-saves-gg -j8 >/dev/null
make -s -C "$D/ps1-gpu-nanoos" DRC=1 BUILD=build-emu-saves CPPFLAGS=$EMU -j8 >/dev/null
make -s -C "$D/n64-mupen-nanoos" BUILD=build-emu-saves CPPFLAGS=$EMU -j8 build-emu-saves/game.bin >/dev/null
