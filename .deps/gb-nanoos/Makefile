NANOOS_DIR ?= ../NanoOS
APP_NAME   := gb
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter $(EXTRA_CFLAGS)
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/gb_main.c src/nano_ui.c
APP_LIBS   := build/engine/gbcore.a

include $(NANOOS_DIR)/sdk/app.mk

build/engine/gbcore.a: FORCE
	$(MAKE) -C engine -f engine.mk
FORCE:
