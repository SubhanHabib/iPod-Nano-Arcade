ROOT := $(abspath ../../..)
NANO_SDK ?= $(abspath $(ROOT)/../iPodNanoAndroid/.cache/nanoapps)
APP_NAME := beach-test
GL_SURFACE := 1
SRCS := ../arcade/launcher.c ../arcade/video-gl.c
EXTRA_CFLAGS := -DNANO_BEACH_TEST -I.. -Ibuild
include $(NANO_SDK)/sdk/hb_app.mk
PS1_BUILD := $(ROOT)/build/nano-c1/hardware/ps1
.PHONY: core
core:
	$(MAKE) -C ../ps1 BEACH_BENCH=1 BUILD=$(PS1_BUILD)
$(PS1_BUILD)/ps1.hbapp: core ;
$(BUILD)/cores.h: $(PS1_BUILD)/ps1.hbapp pack-core.py | $(BUILD)
	$(PYTHON) pack-core.py $(PS1_BUILD) $(BUILD)
$(BUILD)/beach-test.reloc.elf: $(BUILD)/cores.h ../module.h ../arcade/video-gl.h
