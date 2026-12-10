# PCSX glue for NanoOS: newlib headers, Thumb, soft float (matches nano-pcsx.a).
root := $(abspath ../../..)
retail := $(root)/experiments/nano-arcade/ps1/retail
pcsx := $(root)/.deps/nano-pcsx
ifeq ($(DRC),1)
DRCDEF := -DNANO_DRC -I$(abspath ../drc/include)
endif
out := $(abspath ../build/engine)
flags := -O2 -mthumb -mcpu=cortex-a5 -mfloat-abi=soft -mno-unaligned-access -mword-relocations -fno-jump-tables -fno-pic -ffunction-sections -fdata-sections -fno-common \
  -I$(retail)/include -I$(retail) -isystem $(root)/.deps/nano-newlib/usr/include/newlib -I$(pcsx)/deps/libretro-common/include
$(out)/ps1glue.a: $(out)/glue.o
	rm -f $@; arm-none-eabi-ar rcs $@ $^
$(out)/glue.o: glue.c ../src/ps1_core.h engine.mk FORCE
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) $(DRCDEF) $(GLUEFLAGS) -c $< -o $@
FORCE:
