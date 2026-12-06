ROOT := $(abspath ../../..)
NANO_SDK ?= $(ROOT)/../iPodNanoAndroid/.cache/nanoapps
APP_NAME := crash
RAW_SURFACE := 1
SRCS := surface.c
include $(NANO_SDK)/sdk/hb_app.mk
ENGINE_DIR := $(ROOT)/build/nano-c1
CLIB := $(ROOT)/.deps/nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp
LDLIBS := $(ENGINE_DIR)/engine.a -Wl,--start-group $(CLIB)/libm.a $(CLIB)/libc_nano.a $(LIBGCC) -Wl,--end-group
$(BUILD)/crash.reloc.elf: $(ENGINE_DIR)/engine.a ../controller.inc ../../nano-controls.h ../../nano-touch.h
.PHONY: engine
engine:
	$(PYTHON) prepare.py
	$(MAKE) -f engine.mk
$(ENGINE_DIR)/engine.a: engine ;
# Optional newlib float formatting and C++ unwind hooks are weak references.
RELOC_LDFLAGS += -Wl,--defsym=_printf_float=0,--defsym=__call_exitprocs=0
RELOC_LDFLAGS += -Wl,--defsym=__cxa_begin_cleanup=0,--defsym=__cxa_call_unexpected=0,--defsym=__cxa_type_match=0,--defsym=__gnu_Unwind_Find_exidx=0
# No language exceptions are used. Discard the optional EH personality
# referenced by ARM library metadata before the relocatable payload is packed.
RELOC_LDFLAGS += -Wl,--defsym=__aeabi_unwind_cpp_pr0=0,--defsym=__aeabi_unwind_cpp_pr1=0,--defsym=__aeabi_unwind_cpp_pr2=0
