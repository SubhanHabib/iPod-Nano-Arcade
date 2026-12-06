ROOT := $(abspath ../../..)
NANO_SDK ?= $(ROOT)/../iPodNanoAndroid/.cache/nanoapps
APP_NAME := n64
RAW_SURFACE := 1
SRCS := surface.c cartridge.c ../ps1/retail/disc-stream.c
include $(NANO_SDK)/sdk/hb_app.mk
SDK_SRCS := $(filter-out $(SDK_DIR)/hb_fs.c,$(SDK_SRCS))
ENGINE := $(ROOT)/build/nano-n64/engine.a
CLIB := $(ROOT)/.deps/nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp
LDLIBS := $(ENGINE) -Wl,--start-group $(CLIB)/libm.a $(CLIB)/libc_nano.a $(LIBGCC) -Wl,--end-group
$(BUILD)/$(APP_NAME).reloc.elf: $(ENGINE)
.PHONY: engine
engine:
	$(PYTHON) prepare-engine.py
	$(MAKE) -C $(ROOT) -f experiments/nano-arcade/n64/engine.mk
$(ENGINE): engine ;
$(BUILD)/$(APP_NAME).reloc.elf: ../fps-hud.h
