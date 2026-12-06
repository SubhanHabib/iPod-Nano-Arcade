ROOT := $(abspath ../../..)
NANO_SDK ?= $(ROOT)/../iPodNanoAndroid/.cache/nanoapps
FULL := $(ROOT)/build/nano-c1-full
GOOL_AOT ?= 1
BUILD ?= $(if $(filter 1,$(GOOL_AOT)),$(FULL)/compiled/crash,$(FULL)/crash)
APP_NAME := crash
GL_SURFACE := 1
SRCS := surface.c ../arcade/video-gl.c
EXTRA_CFLAGS := -I..
include $(NANO_SDK)/sdk/hb_app.mk
ENGINE := $(ROOT)/build/nano-c1/engine.a
up := $(ROOT)/.deps/crash-c1/src
c1flags := -O2 -mcpu=cortex-a5 -mthumb -mfloat-abi=soft -mword-relocations -ffunction-sections -fdata-sections -fno-pic -fno-jump-tables -fno-strict-aliasing -fwrapv -fplan9-extensions -std=gnu11 -DXTEINK_CRASH_PRO -I../crash -idirafter $(NANO_SDK)/sdk -iquote$(up) -iquote$(up)/pc/gfx -isystem$(ROOT)/.deps/nano-newlib/usr/include/newlib -Wno-int-conversion -Wno-incompatible-pointer-types
clib := $(ROOT)/.deps/nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp
LDLIBS := $(FULL)/scene.o $(FULL)/gpu.o $(ENGINE) -Wl,--start-group $(clib)/libm.a $(clib)/libc_nano.a $(LIBGCC) -Wl,--end-group
RELOC_LDFLAGS += -Wl,--defsym=_printf_float=0,--defsym=__call_exitprocs=0,--defsym=__cxa_begin_cleanup=0,--defsym=__cxa_call_unexpected=0,--defsym=__cxa_type_match=0,--defsym=__gnu_Unwind_Find_exidx=0,--defsym=__aeabi_unwind_cpp_pr0=0,--defsym=__aeabi_unwind_cpp_pr1=0
$(ENGINE):
	$(MAKE) -C ../crash engine PYTHON=$(PYTHON)
$(ROOT)/build/nano-c1/src/scene.c: $(ENGINE) ;
$(FULL)/scene.c: prepare.py $(ROOT)/build/nano-c1/src/scene.c
	$(PYTHON) prepare.py
$(FULL)/scene.o: $(FULL)/scene.c
	arm-none-eabi-gcc $(c1flags) -c $< -o $@
$(FULL)/gpu.o: gpu.c
	arm-none-eabi-gcc $(c1flags) -c $< -o $@
$(BUILD)/crash.reloc.elf: $(ENGINE) $(FULL)/scene.o $(FULL)/gpu.o ../controller.inc
ifeq ($(GOOL_AOT),1)
LDLIBS := $(FULL)/gool-compiled.o $(LDLIBS)
$(BUILD)/crash.reloc.elf: $(FULL)/gool-compiled.o
$(FULL)/gool-compiled.c: compile-gool.py $(foreach dir,$(wildcard $(FULL)/Data/Crash/*),$(wildcard $(dir)/*))
	$(PYTHON) $< $(FULL)/Data/Crash $(FULL)
$(FULL)/gool-compiled.o: $(FULL)/gool-compiled.c
	arm-none-eabi-gcc $(c1flags) -Os -fno-inline-functions-called-once -Wno-return-type -Wno-overflow -c $< -o $@
endif

# Full-disc installation on low-space readers. Raw page directories still load.
miniz := $(ROOT)/.deps/nano-pcsx/deps/libchdr/deps/miniz-3.1.2
inflateflags := -I$(miniz) -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_DEFLATE_APIS -DMINIZ_NO_ZLIB_APIS -DMINIZ_NO_MALLOC
$(FULL)/inflate.o: $(miniz)/miniz.c
	arm-none-eabi-gcc $(c1flags) $(inflateflags) -DNDEBUG -Os -c $< -o $@
$(FULL)/packed-page.o: packed-page.c
	arm-none-eabi-gcc $(c1flags) $(inflateflags) -Os -c $< -o $@
LDLIBS := $(FULL)/packed-page.o $(FULL)/inflate.o $(LDLIBS)
RELOC_LDFLAGS += -Wl,--wrap=nano_load_page
$(BUILD)/crash.reloc.elf: $(FULL)/packed-page.o $(FULL)/inflate.o
