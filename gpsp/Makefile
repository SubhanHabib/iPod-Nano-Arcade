NANO_SYSTEM := Advance
APP_NAME := advance
BUILD ?= $(abspath ../../../build/nano-gpsp/advance)
SRCS := cart-stream.c ../ps1/retail/disc-stream.c ../advance/demo.S ../cart.c ../battery.c ../../nano-genesis/quiet.c
EXTRA_CFLAGS := -DNANO_GBA_COMPACT_CART -DNANO_ADVANCE
include ../common.mk
SDK_SRCS := $(filter-out $(SDK_DIR)/hb_fs.c,$(SDK_SRCS))
trial := $(ROOT)/build/nano-gpsp
clib := $(ROOT)/.deps/nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp
LDLIBS := -Wl,--start-group $(trial)/gpsp.a $(clib)/libc_nano.a $(LIBGCC) -Wl,--end-group
$(BUILD)/advance.reloc.elf: $(trial)/gpsp.a
.PHONY: engine
engine:
	$(PYTHON) prepare.py
	$(MAKE) -f engine.mk
$(trial)/gpsp.a: engine ;
