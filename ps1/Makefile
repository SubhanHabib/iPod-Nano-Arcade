NANO_SYSTEM := PS1
APP_NAME := ps1
PSXE := ../../../.deps/nano-psxe/psx
SRCS := core.c gpu.c console.c ../battery.c retail/disc-stream.c retail/stack.S retail/card-storage.S $(PSXE)/cpu.c demo.S ../../nano-genesis/quiet.c
EXTRA_CFLAGS := -I$(PSXE) -include compat.h -Wno-incompatible-pointer-types -Wno-address-of-packed-member
MATH_FUNCS := s_roundf s_floorf s_floor s_isfinite
include ../math.mk
include ../common.mk
SDK_SRCS := $(filter-out $(SDK_DIR)/hb_fs.c,$(SDK_SRCS))
LLVM_BIN ?= /opt/homebrew/opt/llvm/bin
$(BUILD)/GpuTest.exe: gpu-test.s wrap-exe.py | $(BUILD)
	$(LLVM_BIN)/llvm-mc -triple=mipsel-unknown-none -mcpu=mips1 -filetype=obj $< -o $(BUILD)/demo.o
	$(LLVM_BIN)/llvm-objcopy -O binary --only-section=.text $(BUILD)/demo.o $(BUILD)/demo.bin
	$(PYTHON) wrap-exe.py $(BUILD)/demo.bin $@
$(BUILD)/$(APP_NAME).reloc.elf: $(BUILD)/GpuTest.exe $(PSXE)/dev/gpu.c $(PSXE)/cpu.h $(PSXE)/dev/gpu.h

PCSX ?= $(ROOT)/.deps/nano-pcsx
NEWLIB := $(ROOT)/.deps/nano-newlib/usr
CLIB := $(NEWLIB)/lib/arm-none-eabi/newlib/thumb/nofp
RETAIL_OBJS := $(addprefix $(BUILD)/retail-,bridge.o files.o arena.o) $(BUILD)/native-hash.o
PORT_FLAGS := -O2 -mthumb -mcpu=cortex-a8 -mfloat-abi=soft -mword-relocations -fno-jump-tables -fno-pic -ffunction-sections -fdata-sections -fno-common -Iretail/include -I$(NANO_SDK)/sdk -isystem $(NEWLIB)/include/newlib -I$(PCSX)/deps/libretro-common/include
CFLAGS += -DNANO_PS1_DISC
$(BUILD)/retail-%.o: retail/%.c retail/bridge.h retail/disc-format.h retail/include/dirent.h ../core.h | $(BUILD)
	$(CC) $(PORT_FLAGS) -c $< -o $@
ifeq ($(BEACH_BENCH),1)
CFLAGS += -DNANO_BEACH_TEST
PORT_FLAGS += -DNANO_BEACH_TEST -I$(PCSX)/include -I$(PCSX)/libpcsxcore
RETAIL_OBJS += $(BUILD)/retail-beach-test.o
$(BUILD)/retail-beach-test.o: ../crash/beach-meter.h
endif
$(BUILD)/native-hash.o: $(PCSX)/deps/libretro-common/hash/lrc_hash.c | $(BUILD)
	$(CC) $(PORT_FLAGS) -c $< -o $@
$(BUILD)/retail-files.o: native/pack.h native/accepted.inc
$(BUILD)/retail-arena.o: native/pack.h
$(PCSX)/nano-pcsx.a: native/dispatch.h native/pack.h retail/pcsx.mk retail/scanout.patch retail/main-ram.patch retail/sound-ram.patch retail/cpu-slice.patch retail/nano-poll-loop.h retail/dither.patch retail/memory-card.patch retail/nano-gl.h retail/nano-gl-capture.h ../video.h
	$(MAKE) -C $(PCSX) -f $(CURDIR)/retail/pcsx.mk fpic= ARCH=arm BUILTIN_GPU=peops DYNAREC= TARGET=nano-pcsx.a nano-pcsx.a
$(BUILD)/$(APP_NAME).reloc.elf: $(RETAIL_OBJS) $(PCSX)/nano-pcsx.a ../../nano-touch.h
LDLIBS := $(RETAIL_OBJS) -Wl,--start-group $(PCSX)/nano-pcsx.a $(CLIB)/libm.a $(CLIB)/libc_nano.a $(LIBGCC) -Wl,--end-group
# Newlib nano's integer-only stdio leaves these optional weak hooks absent.
RELOC_LDFLAGS += -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0

RELOC_LDFLAGS += -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free
# Keep the portable scene loader so the packaged ARM code can replay benchmarks.
RELOC_LDFLAGS += -Wl,--undefined=retro_unserialize

ifneq ($(strip $(PAL_PAGE_MANIFEST)),)
PORT_FLAGS += -DNANO_PAL_PAGES='"$(abspath $(PAL_PAGE_MANIFEST))"'
RETAIL_OBJS += $(BUILD)/pal-pages.o
$(BUILD)/retail-arena.o: native/pal/runtime.h
$(BUILD)/pal-pages.o: native/pal/runtime.c native/pal/runtime.h $(PAL_PAGE_MANIFEST) | $(BUILD)
	$(CC) $(PORT_FLAGS) -c $< -o $@
$(BUILD)/$(APP_NAME).reloc.elf: $(BUILD)/pal-pages.o
LDLIBS += $(BUILD)/pal-pages.o
endif
