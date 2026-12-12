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
# FAST_VERTS: vertices in the GL runtime's native word order, copied as words by the runtime
# (GL2_INTERLEAVED_COPY, compiled into this app only) instead of converted per component.
N64_FAST_VERTS ?= 1
# TEX_LOOKUP: the GL runtime finds a texture by name through a verified hash slot instead of
# scanning all 420 objects on every bind/parameter/draw (GL2_TEXTURE_FAST_LOOKUP, this app only).
N64_TEX_LOOKUP ?= 1
# 1 = binding a texture or selecting a unit keeps the GL runtime's cached packet header (the header
# words are compared exactly anyway), so most draws send a hit or a delta header instead of ~61
# words (GL2_BIND_KEEPS_HEADER, this app only). 0 = every bind drops it (stock).
N64_HDR_KEEP ?= 1
# CLIENT_ASYNC: ring words (32 KB) for queuing triangle draws' vertex words to the kernel's FIQ/DMA
# FIFO feeder instead of storing them with the CPU (GL2_CLIENT_ASYNC, this app only). 0 = synchronous.
N64_CLIENT_ASYNC ?= 8192
# ASYNC_MODES: with CLIENT_ASYNC, rectangles (4-vertex strips), fans and sequential triangle draws
# are queued too; a synchronous packet first drains the whole queue (GL2_CLIENT_ASYNC_MODES). 0 = triangles only.
N64_ASYNC_MODES ?= 1
# GPU_COMBINE: combiners whose fold mixes texture and constant in RGB with a grey part are drawn
# exactly by two more native-combiner programs instead of the CPU approximation.
N64_GPU_COMBINE ?= 1
# TEX_MEMO: a texture-cache update whose inputs equal the last hit's on that unit is skipped
# (gles2n64 re-ran it, CRC included, for every draw after the first texture change).
N64_TEX_MEMO ?= 0
# PIC_COLS: in landscape the GPU picture is kept in the panel's column order, so the frame-end
# copy and the blit are straight runs instead of two transposes. 0 = rows of 320 (as before).
N64_PIC_COLS ?= 1
# MERGE_DRAWS: a triangle draw under the same GL state as the previous one is appended to it and
# both go out as one GL draw (flushed before any texture call, rect, clear or frame end). 0 = one each.
N64_MERGE_DRAWS ?= 1
# KEEP_ARRAYS: the vertex-attribute pointers are set only when the array changes. 0 = before every draw.
N64_KEEP_ARRAYS ?= 1
# BURST_BLIT: the landscape picture blit and side clear store 4 words per STM into the
# Strongly-ordered LCD back buffer (one bus write per word before). COPY_PLD: the frame
# copy-out preloads the cached alias ahead of its reads. 0 = the previous loops.
N64_BURST_BLIT ?= 1
N64_COPY_PLD ?= 1
# FRAMESKIP: 1 = the display lists of every other frame are not drawn (the game runs every frame,
# every other picture is drawn, copied and shown: faster game, fewer pictures). 0 = draw all.
N64_FRAMESKIP ?= 0
# DIRECT_OUT: the frame copy-out also stores the landscape picture straight into the LCD back
# buffer, so the app skips its own blit of that picture. 0 = the app blits it.
N64_DIRECT_OUT ?= 0
# DEFER_COLLECT: the swap starts the GPU render and returns (queued window surface, device
# kernel only); the picture is read back and copied at the next VI or display list, so the
# render overlaps the game's CPU work (one frame later on screen). 0 = wait at the swap.
# 2 = NanoEmu test of the deferred read-back (the frame is still ended at the swap).
N64_DEFER_COLLECT ?= 0
# PAD_RUNS: landscape touch controls (stick included) drawn from recorded runs, each
# translucent run blending one straight stretch of the picture. 0 = shape maths per pixel.
N64_PAD_RUNS ?= 1
# extra defines for the Mupen64Plus core only (CPU/dynarec experiments)
N64_CORE_EXTRA ?=
N64_OPTS := -DN64_ARENA_SMALL=$(N64_ARENA_SMALL) -DN64_ALIAS_READBACK=$(N64_ALIAS_READBACK) -DN64_CPU_PICTURE=$(N64_CPU_PICTURE) -DN64_MK64_FIX=$(N64_MK64_FIX) -DN64_NEVER_SOFT=$(N64_NEVER_SOFT) \
  -DN64_RDRAM_ARENA=$(N64_RDRAM_ARENA) -DN64_NEAR_CLIP=$(N64_NEAR_CLIP) -DN64_NV_NATIVE=$(N64_FAST_VERTS) -DN64_GPU_COMBINE=$(N64_GPU_COMBINE) -DN64_TEX_MEMO=$(N64_TEX_MEMO) -DN64_PIC_COLS=$(N64_PIC_COLS) \
  -DN64_MERGE_DRAWS=$(N64_MERGE_DRAWS) -DN64_KEEP_ARRAYS=$(N64_KEEP_ARRAYS) -DN64_CLIENT_ASYNC=$(N64_CLIENT_ASYNC) \
  -DN64_BURST_BLIT=$(N64_BURST_BLIT) -DN64_COPY_PLD=$(N64_COPY_PLD) -DN64_FRAMESKIP=$(N64_FRAMESKIP) -DN64_DIRECT_OUT=$(N64_DIRECT_OUT) -DN64_DEFER_COLLECT=$(N64_DEFER_COLLECT) -DN64_PAD_RUNS=$(N64_PAD_RUNS)
N64_ARENA := $(if $(filter 1,$(N64_ARENA_SMALL)),12058624u,12582912u)
GL2DEFS := -DGL2_EGL_END_ASYNC=$(N64_DEFER_COLLECT) -DGL2_MAX_TEXTURES=420 -DGL2_TEXTURE_SLOT_BYTES=65536u -DGL2_TEXTURE_ARENA_BYTES=$(N64_ARENA) -DGL2_MAX_TEXTURE_SIZE=256 -DGL2_MAX_PROGRAMS=$(if $(filter 1,$(N64_GPU_COMBINE)),7,5) \
  -DGL2_MAX_SHADERS=$(if $(filter 1,$(N64_GPU_COMBINE)),8,6) -DGL2_SHADER_SOURCE_BYTES=1024 -DGL2_FBO_SOFT_SIZE=16 -DGL2_BUFFER_BYTES=4096 -DGL2_MAX_BUFFERS=2
APP_CPPFLAGS += $(GL2DEFS) $(N64_OPTS) -DN64_GL=$(N64_GL)
# GPU frame wait 200 ms (runtime default 50 ms): a heavy N64 frame is slow, not a hung GPU.
APP_CPPFLAGS += -DGL2_WAIT_SCALE=$(N64_WAIT_SCALE)u
ifeq ($(N64_FAST_VERTS),1)
APP_CPPFLAGS += -DGL2_INTERLEAVED_COPY
endif
ifeq ($(N64_TEX_LOOKUP),1)
APP_CPPFLAGS += -DGL2_TEXTURE_FAST_LOOKUP
endif
ifeq ($(N64_HDR_KEEP),1)
APP_CPPFLAGS += -DGL2_BIND_KEEPS_HEADER
endif
APP_CPPFLAGS += -DGL2_CLIENT_ASYNC=$(N64_CLIENT_ASYNC)u -DGL2_CLIENT_ASYNC_MODES=$(N64_ASYNC_MODES)
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/n64core.a
APP_LDLIBS := -Wl,--start-group build/engine/n64core.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0,--defsym=__exidx_start=0,--defsym=__exidx_end=0 \
  -Wl,--defsym=_end=__bss_end

include $(NANOOS_DIR)/sdk/app.mk

build/engine/n64core.a: FORCE
	$(MAKE) -C engine/mupen -f engine.mk GL=$(N64_GL) TC_BITS=$(N64_TC_BITS) 'GL2DEFS=$(GL2DEFS)' 'EXTRA=$(N64_OPTS) $(N64_CORE_EXTRA)'
FORCE:
