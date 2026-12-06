ROOT := $(abspath ../../..)
ANDROID_NANO ?= $(abspath $(ROOT)/../iPodNanoAndroid)
NANO_SDK ?= $(ANDROID_NANO)/.cache/nanoapps
PICO := $(ROOT)/.deps/nano-picodrive
NEWLIB := $(ROOT)/.deps/nano-newlib/usr
CLIB := $(NEWLIB)/lib/arm-none-eabi/newlib/thumb/nofp
APP_NAME := picodrive
RAW_SURFACE := 1
SRCS := nano.c display.c stubs.c ../../nano-genesis/pong.S ../library.c ../audio/audio.c ../battery.c ../module.c
EXTRA_CFLAGS := -DNANO_AUDIO -I.. -I$(PICO) -isystem $(NEWLIB)/include/newlib -Wa,-I$(ROOT)/examples -std=gnu11 \
	-DEMU_C68K -D_USE_DRZ80 -D_ASM_DRAW_C -D_ASM_MEMORY_C -D_ASM_YM2612_C -D_ASM_MISC_C -DNO_SMS -DNDEBUG \
	-Wno-unused-parameter -Wno-sign-compare
include $(NANO_SDK)/sdk/hb_app.mk
RELOC_LDFLAGS += -Wl,--undefined=nano_arcade_entry
RELOC_LDFLAGS += -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0
LDLIBS := -Wl,--start-group $(PICO)/nano-picodrive.a $(CLIB)/libm.a $(CLIB)/libc_nano.a $(LIBGCC) -Wl,--end-group

$(PICO)/nano-picodrive.a: picodrive.mk port.h
	$(MAKE) -C $(PICO) -f $(CURDIR)/picodrive.mk -j8 nano-picodrive.a
$(BUILD)/$(APP_NAME).reloc.elf: $(PICO)/nano-picodrive.a display.h ../video.h ../library.h ../battery.h ../../nano-touch.h ../../nano-controls.h $(ROOT)/examples/Pong.bin
