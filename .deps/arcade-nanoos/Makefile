NANOOS_DIR ?= ../NanoOS
APP_NAME   := arcade
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter $(EXTRA_CFLAGS)
APP_SRCS   := src/arcade.c

include $(NANOOS_DIR)/sdk/app.mk

# a front end: the kernel skips its speed chooser for it (gameabi.h NGAME_HDR_FRONTEND in rsv)
frontend: $(BUILD)/game.bin
	python3 tools/frontend.py $(BUILD)/game.bin
