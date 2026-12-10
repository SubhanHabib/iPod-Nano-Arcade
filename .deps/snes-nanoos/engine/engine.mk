# The glue, compiled like the core (ARM mode, newlib headers).
root := $(abspath ../../..)
core := $(root)/.deps/nano-snes9x2002
out := $(abspath ../build/engine)
flags := -O2 -marm -mcpu=cortex-a5 -mfloat-abi=soft -mword-relocations -fno-pic -fno-common -ffunction-sections -fdata-sections \
  -fsigned-char -I$(core) -I$(core)/src -I$(core)/libretro -I$(core)/libretro/libretro-common/include \
  -isystem $(root)/.deps/nano-newlib/usr/include/newlib \
  -DARM_ASM -DRIGHTSHIFT_IS_SAR -DHAVE_STRINGS_H -DHAVE_STDINT_H -DHAVE_INTTYPES_H -D__LIBRETRO__ -DUSE_SA1 -DLAGFIX -DNDEBUG=1 -DNANO_SNES
$(out)/snesglue.a: $(out)/glue.o
	rm -f $@; arm-none-eabi-ar rcs $@ $^
$(out)/glue.o: glue.c ../src/snes_core.h engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -c $< -o $@
