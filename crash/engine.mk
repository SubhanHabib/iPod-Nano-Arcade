ROOT := $(abspath ../../..)
out := $(ROOT)/build/nano-c1
up := $(ROOT)/.deps/crash-c1/src
board := $(ROOT)/experiments/crash/src/native
units := main ns cam level gfx gool math misc solid slst pbak pad title audio midi pc_math pc_gfx_soft util_list util_tree copy
objects := $(addprefix $(out)/o/,$(addsuffix .o,$(units) adapter scene raster silent))
flags := -O2 -g -mcpu=cortex-a5 -mthumb -mfloat-abi=soft -mword-relocations -ffunction-sections -fdata-sections -fno-pic -fno-jump-tables -fno-strict-aliasing -fwrapv -fplan9-extensions -std=gnu11 -DXTEINK_CRASH_PRO -I. -iquote$(up) -iquote$(up)/pc/gfx -isystem$(ROOT)/.deps/nano-newlib/usr/include/newlib -Wno-int-conversion -Wno-incompatible-pointer-types -Wno-return-type -Wno-overflow -MMD -MP
$(out)/engine.a: $(objects)
	arm-none-eabi-ar rcs $@ $^
vpath %.c $(out)/src . $(board)
$(out)/o/%.o: %.c
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(flags) -c $< -o $@
-include $(objects:.o=.d)
