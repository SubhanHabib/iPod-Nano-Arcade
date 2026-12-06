NANO_SYSTEM := Advance
APP_NAME := advance
VBA := ../../../experiments/gba/44vba/src
SRCS := core.cpp demo.S ../cart.c ../battery.c $(addprefix $(VBA)/,gba.cpp memory.cpp) rtc.c audio.cpp startup.c ../../nano-genesis/quiet.c
EXTRA_CFLAGS := -I$(VBA) -include compat.h -DFRONTEND_SUPPORTS_RGB565 -DHAVE_STDINT_H -DINLINE=inline -DLSB_FIRST -DXTEINK_ADVANCE -DNANO_GBA_COMPACT_CART -DNANO_ADVANCE -DUSE_FRAME_SKIP=1 -fno-threadsafe-statics -Wno-narrowing
MATH_FUNCS := s_floor e_sqrt e_sqrtf e_pow e_powf s_fabs s_fabsf s_scalbn s_scalbnf s_copysign s_copysignf
ifeq ($(NANO_GBA_JIT),1)
SRCS += thumb-run.S
EXTRA_CFLAGS += -DNANO_GBA_THUMB_JIT -I$(CURDIR)
endif
include ../math.mk
include ../common.mk
$(BUILD)/$(APP_NAME).reloc.elf: $(wildcard $(VBA)/*.h) $(ROOT)/examples/advance/InkPad.gba
# The SDK packer handles plain C data. A C++ init_array has a distinct ELF type
# and uses TARGET1 pointer relocations. Fold both into the normal HRL1 image.
.DEFAULT_GOAL := ready
.PHONY: ready
ready: $(BUILD)/constructors.stamp
$(BUILD)/constructors.stamp: $(BUILD)/$(APP_NAME).hbapp constructors.py
	$(PYTHON) constructors.py $(BUILD)/$(APP_NAME).reloc.elf $< $(BUILD)/with-constructors.tmp
	mv $(BUILD)/with-constructors.tmp $<
	touch $@

ifeq ($(NANO_GBA_JIT),1)
$(BUILD)/$(APP_NAME).reloc.elf: thumb-blocks.inc
endif
