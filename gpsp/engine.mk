root := $(abspath ../../..)
out := $(root)/build/nano-gpsp
src := $(out)/src
incs := -I$(src) -I$(src)/libretro -I$(src)/libretro/libretro-common/include -isystem$(root)/.deps/nano-newlib/usr/include/newlib
flags := -O2 -mcpu=cortex-a5 -marm -mfloat-abi=soft -mword-relocations -ffreestanding -fno-pic -fno-jump-tables -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections -DHAVE_DYNAREC -DARM_ARCH -DHAVE_STDINT_H -DHAVE_INTTYPES_H -D__LIBRETRO__ -DINLINE=inline -DFRONTEND_SUPPORTS_RGB565 -DSMALL_TRANSLATION_CACHE -DROM_BUFFER_SIZE=1 -Dmalloc=nano_gpsp_alloc -Dfree=nano_gpsp_free $(incs)
objects := $(addprefix $(out)/obj/,cpu.o cpu_threaded.o video.o gba_memory.o main.o input.o sound.o serial.o serial_proto.o rfu.o gbp.o cheats.o savestate.o arm_stub.o icache-evict.o bios_data.o bridge.o runtime.o rtc.o)
$(out)/gpsp.a: $(objects)
	arm-none-eabi-ar rcs $@ $^
$(out)/obj/rtc.o: flags += -I$(root)/../iPodNanoAndroid/.cache/nanoapps/sdk
vpath %.c $(src) . ../advance
vpath %.cc $(src)
vpath %.S $(src)/arm $(src) .
$(out)/obj/%.o: %.c
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -MMD -MP -c $< -o $@
$(out)/obj/%.o: %.cc
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=gnu++11 $(flags) -fno-exceptions -fno-rtti -c $< -o $@
$(out)/obj/%.o: %.S
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(flags) -Wa,-I$(src) -c $< -o $@
-include $(objects:.o=.d)
