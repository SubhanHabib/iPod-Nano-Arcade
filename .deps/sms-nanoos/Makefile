# NanoOS Master System and NanoOS Game Gear: one source, two builds.
#   make -C ../NanoOS app APP_DIR=$(pwd)            -> build/game.bin      (Master System, /Data/MasterSystem)
#   make -C ../NanoOS app APP_DIR=$(pwd) GG=1       -> build-gg/game.bin   (Game Gear, /Data/GameGear)
#   add EMU=1 for NanoEmu builds (files served from RAM at 0x0c000000) -> build-emu / build-emu-gg
NANOOS_DIR ?= ../NanoOS
APP_NAME   := sms
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/sms_main.c src/nano_ui.c
ifeq ($(GG),1)
APP_CPPFLAGS += -DNANO_GG
SUFFIX := -gg
endif
ifeq ($(EMU),1)
CPPFLAGS += -DNANO_EMU_FILES_ADDR=0x0c000000u $(if $(EMU_PICK),-DEMU_PICK=$(EMU_PICK))
BUILD := build-emu$(SUFFIX)
else
BUILD := build$(SUFFIX)
endif
PICO := $(abspath ../nano-picodrive-sms)
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build-engine/smsglue.a
APP_LDLIBS := -Wl,--start-group build-engine/smsglue.a $(PICO)/nano-picodrive-sms.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0

include $(NANOOS_DIR)/sdk/app.mk

build-engine/smsglue.a: FORCE
	$(MAKE) -C engine -f engine.mk
FORCE:
