ROOT := $(abspath ../../..)
ANDROID_NANO ?= $(abspath $(ROOT)/../iPodNanoAndroid)
NANO_SDK ?= $(ANDROID_NANO)/.cache/nanoapps
ARM_HEADERS ?= $(ANDROID_NANO)/.cache/api8-r8/include
RAW_SURFACE := 1
SRCS += ../screen.c ../library.c ../module.c ../audio/audio.c ../fastmem.c
EXTRA_CFLAGS += -DNANO_AUDIO -DNANO_SYSTEM=\"$(NANO_SYSTEM)\" -I.. -I$(ROOT)/experiments/nano-genesis/freestanding -idirafter $(ARM_HEADERS) -Wa,-I$(ROOT)/examples -DLONG_BIT=32 -DNDEBUG
include $(NANO_SDK)/sdk/hb_app.mk
RELOC_LDFLAGS += -Wl,--undefined=nano_arcade_entry
$(BUILD)/$(APP_NAME).reloc.elf: ../module.h ../video.h ../controller.inc
$(BUILD)/$(APP_NAME).reloc.elf: ../core.h ../library.h ../../nano-controls.h ../../nano-touch.h ../audio/audio.h ../../nano-touch.h ../common.mk Makefile
