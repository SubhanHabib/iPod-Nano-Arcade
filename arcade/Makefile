ROOT := $(abspath ../../..)
NANO_SDK ?= $(abspath $(ROOT)/../iPodNanoAndroid/.cache/nanoapps)
APP_NAME := arcade
GL_SURFACE := 1
SRCS := launcher.c video-gl.c goodboy.c
BUILD ?= build
EXTRA_CFLAGS := -I.. -I$(BUILD)
include $(NANO_SDK)/sdk/hb_app.mk

CORES := ../../nano-genesis/build/nano_genesis.reloc.elf ../pocket/build/pocket.reloc.elf $(ROOT)/build/nano-gpsp/advance/advance.reloc.elf ../ps1/build/ps1.reloc.elf ../picodrive/build/picodrive.reloc.elf ../advance/build/advance.reloc.elf
$(BUILD)/cores.h: $(CORES) $(CORES:.reloc.elf=.hbapp) ../advance/build/constructors.stamp pack-cores.py | $(BUILD)
	$(PYTHON) pack-cores.py $(BUILD) $(CORES)
$(BUILD)/$(APP_NAME).reloc.elf: $(BUILD)/cores.h ../module.h ../video.h video-gl.h

# Check the sub-builds first, then use their real output timestamps for packing.
.PHONY: gba-modules
gba-modules:
	$(MAKE) -C ../gpsp BUILD=$(ROOT)/build/nano-gpsp/advance PYTHON="$(PYTHON)"
	$(MAKE) -C ../advance PYTHON="$(PYTHON)"
$(ROOT)/build/nano-gpsp/advance/advance.reloc.elf $(ROOT)/build/nano-gpsp/advance/advance.hbapp ../advance/build/advance.reloc.elf ../advance/build/advance.hbapp ../advance/build/constructors.stamp: | gba-modules
	@test -f "$@"
$(BUILD)/$(APP_NAME).reloc.elf: goodboy.h
$(BUILD)/$(APP_NAME).reloc.elf: ../fps-hud.h
