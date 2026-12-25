# The stand-in front end of the save test: starts one game again and again (see ../run.py).
NANOOS_DIR ?= $(abspath ../../../.deps/NanoOS)
APP_NAME   := savetest
APP_USE_LIBC := 1
APP_CFLAGS := -O2
APP_SRCS   := src/fe.c
include $(NANOOS_DIR)/sdk/app.mk
