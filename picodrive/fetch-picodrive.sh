#!/bin/sh
# Fetch PicoDrive (GPLv2, with Cyclone 68k and DrZ80 ARM cores) into .deps and generate Cyclone.s.
# The build then needs an ARM readelf on PATH as "readelf" for mkoffsets.sh (see Makefile).
set -e
DEPS=$(cd "$(dirname "$0")/../../../.deps" && pwd)
DIR="$DEPS/nano-picodrive"
[ -d "$DIR/.git" ] || git clone https://github.com/notaz/picodrive.git "$DIR"
git -C "$DIR" checkout 26ecb2b6
git -C "$DIR" submodule update --init cpu/cyclone pico/cd/libchdr pico/sound/emu2413 platform/common/dr_libs platform/libpicofe
make -C "$DIR/cpu/cyclone" CONFIG_FILE=../cyclone_config.h HAVE_ARMv6=1
