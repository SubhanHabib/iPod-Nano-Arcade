NANOOS_DIR ?= ../NanoOS
APP_NAME   := gba
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/gba_main.c src/nano_ui.c
APP_LIBS   := build/engine/gpsp.a

include $(NANOOS_DIR)/sdk/app.mk

build/engine/gpsp.a: FORCE
	$(MAKE) -C engine -f engine.mk
FORCE:
