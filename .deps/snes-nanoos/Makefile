NANOOS_DIR ?= ../NanoOS
APP_NAME   := snes
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/snes_main.c src/nano_ui.c
CORE := $(abspath ../nano-snes9x2002)
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/snesglue.a $(CORE)/nano-snes9x2002.a
APP_LDLIBS := -Wl,--start-group build/engine/snesglue.a $(CORE)/nano-snes9x2002.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0

include $(NANOOS_DIR)/sdk/app.mk

build/engine/snesglue.a: FORCE
	$(MAKE) -C engine -f engine.mk
$(CORE)/nano-snes9x2002.a: FORCE
	$(MAKE) -C $(CORE) -f $(abspath engine/snes9x.mk) NEWLIB=$(abspath ../nano-newlib/usr/include/newlib)
FORCE:
