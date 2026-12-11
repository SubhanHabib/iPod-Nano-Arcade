NANOOS_DIR ?= ../NanoOS
# N64 on Mupen64Plus (GPL-2.0): ARM new_dynarec CPU, cxd4 RSP (CC0), rokuyon RDP (GPL-3.0)
APP_NAME   := n64
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/n64_main.c src/nano_ui.c
# GPU path: gles2n64 (GPL-2.0) HLE graphics drawn by the MBX through the NanoOS GLES2 runtime.
# The SDK's GL objects must see the same limits as the engine (engine.mk GL2DEFS).
N64_GL ?= 1
# Changes after 2647e4f0 (the last build that kept the GPU on the device), each off by default
# (make N64_ALIAS_READBACK=1 ...): ARENA_SMALL 11.5 MB texture arena (12 MB otherwise),
# ALIAS_READBACK frame copy through the cached alias, CPU_PICTURE CPU-drawn VI picture after
# 30 VIs without GL, MK64_FIX frame-end idle upload and glGenTextures retry (on from dev8). The 8 MB RDRAM
# for DK64/Majora/Perfect Dark is always on (only those games).
N64_ARENA_SMALL ?= 0
# ALIAS_READBACK on again from dev11: the uncached copy-out took 19.9 ms on device (dev10);
# the 362b failure it was blamed for was the race TA overflow (fixed by NEAR_CLIP).
N64_ALIAS_READBACK ?= 1
N64_CPU_PICTURE ?= 0
N64_MK64_FIX ?= 1
# On by default from dev8: GPU recoveries never switch to soft RDP (only a GPU that never
# showed a picture does); and the GPU frame wait is 500 ms (the kernel's cap), not 200 ms.
N64_NEVER_SOFT ?= 1
N64_WAIT_SCALE ?= 10
# On from dev9: RDRAM_ARENA puts every game's RDRAM (4 MB) in the GPU arena's cached alias, as
# the 8 MB games already do, which frees 4 MB of heap for TC_BITS 23 (8 MB dynarec cache; the
# 4 MB one was recompiled ~1000 blocks/s in the MK64 race). NEAR_CLIP clips triangles that cross
# the near plane on the CPU (they appear exactly at race start in MK64 and RR64).
N64_RDRAM_ARENA ?= 1
N64_TC_BITS ?= 23
N64_NEAR_CLIP ?= 1
N64_OPTS := -DN64_ARENA_SMALL=$(N64_ARENA_SMALL) -DN64_ALIAS_READBACK=$(N64_ALIAS_READBACK) -DN64_CPU_PICTURE=$(N64_CPU_PICTURE) -DN64_MK64_FIX=$(N64_MK64_FIX) -DN64_NEVER_SOFT=$(N64_NEVER_SOFT) \
  -DN64_RDRAM_ARENA=$(N64_RDRAM_ARENA) -DN64_NEAR_CLIP=$(N64_NEAR_CLIP)
N64_ARENA := $(if $(filter 1,$(N64_ARENA_SMALL)),12058624u,12582912u)
GL2DEFS := -DGL2_MAX_TEXTURES=420 -DGL2_TEXTURE_SLOT_BYTES=65536u -DGL2_TEXTURE_ARENA_BYTES=$(N64_ARENA) -DGL2_MAX_TEXTURE_SIZE=256 -DGL2_MAX_PROGRAMS=5 \
  -DGL2_MAX_SHADERS=6 -DGL2_SHADER_SOURCE_BYTES=1024 -DGL2_FBO_SOFT_SIZE=16 -DGL2_BUFFER_BYTES=4096 -DGL2_MAX_BUFFERS=2
APP_CPPFLAGS += $(GL2DEFS) $(N64_OPTS) -DN64_GL=$(N64_GL)
# GPU frame wait 200 ms (runtime default 50 ms): a heavy N64 frame is slow, not a hung GPU.
APP_CPPFLAGS += -DGL2_WAIT_SCALE=$(N64_WAIT_SCALE)u
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/n64core.a
APP_LDLIBS := -Wl,--start-group build/engine/n64core.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0,--defsym=__exidx_start=0,--defsym=__exidx_end=0 \
  -Wl,--defsym=_end=__bss_end

include $(NANOOS_DIR)/sdk/app.mk

build/engine/n64core.a: FORCE
	$(MAKE) -C engine/mupen -f engine.mk GL=$(N64_GL) TC_BITS=$(N64_TC_BITS) 'GL2DEFS=$(GL2DEFS)' 'EXTRA=$(N64_OPTS)'
FORCE:
