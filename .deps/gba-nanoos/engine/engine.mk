# gpSP engine for NanoOS: the prepared Arcade sources (build/nano-gpsp/src),
# without Arcade's bridge/runtime/rtc. ARM code, soft float (matches the SDK).
ROM_MB ?= 12
root := $(abspath ../../..)
src := $(root)/build/nano-gpsp/src
arcade := $(root)/experiments/nano-arcade
out := $(abspath ../build/engine)
incs := -I$(src) -I$(src)/libretro -I$(src)/libretro/libretro-common/include -isystem$(root)/.deps/nano-newlib/usr/include/newlib
flags := -O2 -mcpu=cortex-a5 -marm -mfloat-abi=soft -mno-unaligned-access -mword-relocations -ffreestanding -fno-pic -fno-jump-tables -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections -DHAVE_DYNAREC -DARM_ARCH -DHAVE_STDINT_H -DHAVE_INTTYPES_H -D__LIBRETRO__ -DINLINE=inline -DFRONTEND_SUPPORTS_RGB565 -include $(abspath gpsp_config_nano.h) -DROM_BUFFER_SIZE=$(ROM_MB) -Dmalloc=nano_gpsp_alloc -Dfree=nano_gpsp_free $(incs)
objects := $(addprefix $(out)/,cpu.o cpu_threaded.o video.o gba_memory.o main.o input.o sound.o serial.o serial_proto.o rfu.o gbp.o cheats.o savestate.o arm_stub.o bios_data.o bridge.o fastmem.o)
$(out)/gpsp.a: $(objects)
	rm -f $@; arm-none-eabi-ar rcs $@ $^
vpath %.c $(src) . $(arcade)
vpath %.cc $(src)
vpath %.S $(src)/arm $(src)
$(out)/%.o: %.c
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -MMD -MP -c $< -o $@
$(out)/%.o: %.cc
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=gnu++11 $(flags) -fno-exceptions -fno-rtti -c $< -o $@
$(out)/%.o: %.S
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(flags) -Wa,-I$(src) -c $< -o $@
-include $(objects:.o=.d)
