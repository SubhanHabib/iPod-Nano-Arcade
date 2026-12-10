# Build the snes9x2002 core (libretro/snes9x2002, ARM_ASM renderers, C 65c816/SPC700)
# as an ARM-mode, soft-float archive for NanoOS. libretro.c is replaced by engine/glue.c.
# Invoke: make -C ../nano-snes9x2002 -f <absolute path to this file>
NEWLIB ?= $(abspath ../nano-newlib/usr/include/newlib)
CC := arm-none-eabi-gcc
AR := arm-none-eabi-ar
CFLAGS := -O2 -marm -mcpu=cortex-a5 -mfloat-abi=soft -mword-relocations -fno-pic -fno-common \
	-ffunction-sections -fdata-sections -fomit-frame-pointer -finline -fsigned-char -ffast-math -fno-strict-aliasing \
	-I. -Ilibretro -Ilibretro/libretro-common/include -Isrc -isystem $(NEWLIB) \
	-DARM_ASM -DRIGHTSHIFT_IS_SAR -DHAVE_STRINGS_H -DHAVE_STDINT_H -DHAVE_INTTYPES_H -D__LIBRETRO__ \
	-DUSE_SA1 -DLAGFIX -DNDEBUG=1 -DNANO_SNES \
	-Wno-unused-parameter -Wno-parentheses -Wno-incompatible-pointer-types -Wno-implicit-function-declaration
CORE := apu apuaux c4 c4emu cheats cheats2 clip data dsp1 fxemu fxinst globals dma memmap cpu cpuexec cpuops \
	sa1 sa1cpu sdd1 sdd1emu snapshot soundux spc700 srtc ppu rops mode7new mode7 mode7add mode7add1_2 mode7sub \
	mode7sub1_2 mode7prio mode7addprio mode7add1_2prio mode7subprio mode7sub1_2prio gfx16 tile16 tile16add \
	tile16add1_2 tile16fadd1_2 tile16sub tile16sub1_2 tile16fsub1_2
SRCS := $(addprefix src/,$(addsuffix .c,$(CORE))) libretro/libretro-common/streams/memory_stream.c
OBJS := $(addprefix nano-build/,$(SRCS:.c=.o))
nano-snes9x2002.a: $(OBJS)
	rm -f $@ && $(AR) rcs $@ $^
nano-build/%.o: %.c $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D) && $(CC) $(CFLAGS) -c $< -o $@
