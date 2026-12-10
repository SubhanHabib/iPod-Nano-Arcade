NANOOS_DIR ?= ../NanoOS
APP_NAME   := nes
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter $(NES_CFLAGS)
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/nes_main.c src/nano_ui.c
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/nesglue.a
APP_LDLIBS := -Wl,--start-group build/engine/nesglue.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0,--defsym=__exidx_start=0,--defsym=__exidx_end=0

include $(NANOOS_DIR)/sdk/app.mk

build/engine/nesglue.a: FORCE
	$(MAKE) -C engine -f engine.mk
FORCE:
