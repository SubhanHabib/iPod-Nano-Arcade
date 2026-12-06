ROOT := $(abspath ../../..)
NANO_SDK ?= $(abspath $(ROOT)/../iPodNanoAndroid/.cache/nanoapps)
APP_NAME := pocket-test
GL_SURFACE := 1
SRCS := test.c ../arcade/video-gl.c
EXTRA_CFLAGS := -I.. -I../arcade/build
include $(NANO_SDK)/sdk/hb_app.mk
$(BUILD)/$(APP_NAME).reloc.elf: ../arcade/build/cores.h ../video.h ../module.h
$(BUILD)/$(APP_NAME).reloc.elf: ../fps-hud.h
