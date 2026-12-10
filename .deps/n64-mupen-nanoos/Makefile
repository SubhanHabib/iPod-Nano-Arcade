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
GL2DEFS := -DGL2_MAX_TEXTURES=420 -DGL2_TEXTURE_SLOT_BYTES=65536u -DGL2_TEXTURE_ARENA_BYTES=12058624u -DGL2_MAX_TEXTURE_SIZE=256 -DGL2_MAX_PROGRAMS=5 \
  -DGL2_MAX_SHADERS=6 -DGL2_SHADER_SOURCE_BYTES=1024 -DGL2_FBO_SOFT_SIZE=16 -DGL2_BUFFER_BYTES=4096 -DGL2_MAX_BUFFERS=2
APP_CPPFLAGS += $(GL2DEFS) -DN64_GL=$(N64_GL)
# GPU frame wait 200 ms (runtime default 50 ms): a heavy N64 frame is slow, not a hung GPU.
APP_CPPFLAGS += -DGL2_WAIT_SCALE=4u
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/n64core.a
APP_LDLIBS := -Wl,--start-group build/engine/n64core.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0,--defsym=__exidx_start=0,--defsym=__exidx_end=0 \
  -Wl,--defsym=_end=__bss_end

include $(NANOOS_DIR)/sdk/app.mk

build/engine/n64core.a: FORCE
	$(MAKE) -C engine/mupen -f engine.mk GL=$(N64_GL) 'GL2DEFS=$(GL2DEFS)'
FORCE:
