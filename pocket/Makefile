NANO_SYSTEM := Pocket
BUILD ?= build
APP_NAME := pocket
HANDHELD := ../../../lib/Handheld/src
WALNUT := ../../../.deps/walnut-cgb
APU := $(WALNUT)/examples/sdl2/minigb_apu
SRCS := $(APU)/minigb_apu.c core.c ../ps1/retail/disc-stream.c demo.S ../cart.c ../battery.c $(HANDHELD)/handheld.c
EXTRA_CFLAGS = -I$(BUILD)/walnut -I$(APU) -DNANO_POCKET -DMINIGB_APU_AUDIO_FORMAT_S16SYS -I$(HANDHELD) -I$(WALNUT) -DXTEINK_WALNUT -DHANDHELD_RGB565
include ../common.mk
SDK_SRCS := $(filter-out $(SDK_DIR)/hb_fs.c,$(SDK_SRCS))
$(BUILD)/$(APP_NAME).reloc.elf: $(HANDHELD)/handheld.h $(BUILD)/walnut/walnut_cgb.h $(ROOT)/examples/five-lights/FiveLightsColor.gbc


$(BUILD)/walnut/walnut_cgb.h: $(WALNUT)/walnut_cgb.h stat-write.patch
	@mkdir -p $(@D)
	@tr -d '\r' < $< > $@.tmp
	@patch -s $@.tmp < stat-write.patch && mv $@.tmp $@
