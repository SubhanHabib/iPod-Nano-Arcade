# PicoDrive with the Master System / Game Gear core (pico/sms.c) for NanoOS.
# A copy of experiments/nano-arcade/picodrive/picodrive.mk without NO_SMS, built in the
# separate checkout ../nano-picodrive-sms (the Genesis app's ../nano-picodrive is untouched).
# Invoke: make -C ../nano-picodrive-sms -f $(abspath engine/core.mk)
PORT := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
NEWLIB ?= $(abspath ../nano-newlib/usr/include/newlib)
CC := arm-none-eabi-gcc
AR := arm-none-eabi-ar
DEFINES := EMU_C68K _USE_DRZ80 _ASM_DRAW_C _ASM_MEMORY_C _ASM_YM2612_C _ASM_MISC_C NANO_PICODRIVE
CFLAGS := -O2 -marm -mcpu=cortex-a8 -mfloat-abi=soft -mword-relocations -fno-jump-tables -fno-pic \
	-ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing -I. -Izlib -isystem $(NEWLIB) \
	-include $(PORT)port.h -Wno-incompatible-pointer-types -Wno-implicit-function-declaration \
	$(addprefix -D,$(DEFINES))
SRCS := pico/pico.c pico/cart.c pico/memory.c pico/state.c pico/sek.c pico/z80if.c pico/videoport.c \
	pico/draw2.c pico/draw.c pico/mode4.c pico/sms.c pico/misc.c pico/eeprom.c pico/patch.c pico/media.c \
	pico/cd/mcd.c pico/cd/memory.c pico/cd/sek.c pico/cd/cdc.c pico/cd/cdd.c pico/cd/cd_image.c \
	pico/cd/cd_parse.c pico/cd/gfx.c pico/cd/gfx_dma.c pico/cd/misc.c pico/cd/pcm.c pico/cd/megasd.c \
	pico/pico/pico.c pico/pico/memory.c pico/pico/xpcm.c pico/carthw/carthw.c pico/carthw/eeprom_spi.c \
	pico/carthw/svp/svp.c pico/carthw/svp/memory.c pico/carthw/svp/ssp16.c \
	pico/sound/sound.c pico/sound/resampler.c pico/sound/sn76496.c pico/sound/ym2612.c pico/sound/ym2413.c \
\
	pico/draw_arm.S pico/draw2_arm.S pico/memory_arm.S pico/sound/ym2612_arm.S pico/misc_arm.s \
	pico/cd/misc_arm.s pico/sound/mix_arm.S pico/m68kif_cyclone.s cpu/cyclone/Cyclone.s \
	cpu/cyclone/tools/idle.s cpu/DrZ80/drz80.S cpu/drc/cmn.c zlib/inflate.c zlib/inffast.c zlib/inftrees.c zlib/crc32.c zlib/adler32.c zlib/zutil.c unzip/unzip.c pico/32x/32x.c pico/32x/memory.c pico/32x/draw.c pico/32x/sh2soc.c pico/32x/pwm.c cpu/sh2/sh2.c cpu/sh2/mame/sh2pico.c
OBJS := $(addprefix nano-build/,$(addsuffix .o,$(basename $(SRCS))))

nano-picodrive-sms.a: $(OBJS)
	rm -f $@ && $(AR) rcs $@ $^
# pico/pico_int_offs.h and cpu/cyclone/Cyclone.s come generated with the copy (the struct
# layout does not depend on NO_SMS).
nano-build/%.o: %.c pico/pico_int_offs.h $(PORT)port.h $(PORT)core.mk
	@mkdir -p $(@D) && $(CC) $(CFLAGS) -c $< -o $@
nano-build/%.o: %.S pico/pico_int_offs.h
	@mkdir -p $(@D) && $(CC) $(CFLAGS) -c $< -o $@
nano-build/%.o: %.s
	@mkdir -p $(@D) && $(CC) $(CFLAGS) -c $< -o $@
