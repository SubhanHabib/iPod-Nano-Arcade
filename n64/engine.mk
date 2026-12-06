root := $(abspath .)
dir := build/nano-n64
inc := $(dir)/headers/usr/include/newlib/c++/14.2.1
src := $(dir)/port/src
local := experiments/nano-arcade/n64
libc := .deps/nano-newlib/usr/include/newlib
names := cpu cpu_cp0 cpu_cp1 rsp rsp_cp0 rsp_cp2 ai mi si pi rdp vi pif memory
objects := $(addprefix $(dir)/o/, $(addsuffix .o,$(names))) $(dir)/o/port.o
flags := -std=c++17 -O2 -mthumb -mcpu=cortex-a5 -mfloat-abi=soft -fno-builtin -mword-relocations -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffunction-sections -fdata-sections -fno-pic -fno-jump-tables -DNANO_N64 -DLOG_LEVEL=0 -I$(local) -I$(src) -isystem$(inc) -isystem$(inc)/arm-none-eabi -isystem$(libc)
all: $(dir)/engine.a
$(dir)/engine.a: $(objects)
	arm-none-eabi-ar rcs $@ $^
$(dir)/o/%.o: $(src)/%.cpp $(local)/port.h
	@mkdir -p $(@D)
	arm-none-eabi-g++ $(flags) -c $< -o $@
$(dir)/o/port.o: $(local)/port.cpp $(local)/port.h
	@mkdir -p $(@D)
	arm-none-eabi-g++ $(flags) -c $< -o $@

# Use the shared PAL devices, banked RAM accessors and cartridge DMA.
$(addprefix $(dir)/o/,ai.o pif.o vi.o pi.o memory.o): $(dir)/o/%.o: experiments/n64/src/%.cpp experiments/n64/src/region.h experiments/n64/src/memory.h experiments/n64/src/port.h $(local)/port.h
	@mkdir -p $(@D)
	arm-none-eabi-g++ $(flags) -c $< -o $@
