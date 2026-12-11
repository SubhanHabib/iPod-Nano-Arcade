# ARM-mode PCSX with the ari64 dynarec. make -C ../nano-pcsx-drc -f <abs path to this> ...
PORT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../../../experiments/nano-arcade/ps1/retail)/
DRC := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
STATIC_LINKING = 1
DYNAREC = ari64
NDRC_THREAD = 0
BASE_ADDR_DYNAMIC = 1
BUILTIN_GPU = peops
USE_ASYNC_CDROM = 0
USE_ASYNC_GPU = 0
USE_ASYNC_SPU = 0
USE_RTHREADS = 0
HAVE_CHD = 0
USE_LIBRETRO_VFS = 0
HAVE_PHYSICAL_CDROM = 0
NO_MMAP = 1
NO_POSIX_MEMALIGN = 1
platform = unix
fpic =
ARCH = arm
TARGET = nano-pcsx.a
ARM_INCLUDES ?= ../nano-newlib/usr/include/newlib
CC = arm-none-eabi-gcc -I$(DRC)include -I$(PORT)/include -isystem $(ARM_INCLUDES)
CXX = arm-none-eabi-g++ -I$(DRC)include -I$(PORT)/include -isystem $(ARM_INCLUDES)
AR = arm-none-eabi-ar
override CFLAGS_OPT = -O2 -marm -mcpu=cortex-a8 -mfloat-abi=soft -mword-relocations -fno-jump-tables -fno-common -fno-pic -Wno-incompatible-pointer-types -Wno-implicit-function-declaration -DNO_DYLIB -DNO_SOCKET
include Makefile.libretro
plugins/dfsound/arm_utils.o: CFLAGS += -DTEXRELS_FORBIDDEN
plugins/dfsound/arm_utils.o: $(DRC)drc.mk

# gpulib allocates only its guarded VRAM through these two functions.
plugins/gpulib/gpu.o: CFLAGS += -Dcalloc=nano_vram_calloc -Dfree=nano_vram_free
plugins/gpulib/gpu.o: $(DRC)drc.mk
frontend/libretro-nano.c: frontend/libretro.c $(PORT)/scanout.patch $(DRC)drc.mk
	patch -s -o $@ $< < $(PORT)/scanout.patch
	perl -pi -e 's/^   bgr_to_fb_func \*bgr_to_fb = pl_rearmed_cbs.cspace_blit;/   { extern int nano_gl_mode; extern void nano_gl_flip(void); if (nano_gl_mode) { nano_gl_flip(); vout_fb_dirty = 1; return; } }\n$$&/' $@
frontend/libretro.o: frontend/libretro-nano.c plugins/gpulib/gpu_vram.h $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -DHAVE_NO_LANGEXTRA -c frontend/libretro-nano.c -o $@
libpcsxcore/psxinterpreter-nano.c: libpcsxcore/psxinterpreter.c $(PORT)/cpu-slice.patch
	patch -s -o $@ $< < $(PORT)/cpu-slice.patch
libpcsxcore/psxinterpreter.o: libpcsxcore/psxinterpreter-nano.c $(PORT)/nano-poll-loop.h $(PORT)/../native/dispatch.h $(PORT)/../native/pack.h $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(PORT) -O3 -marm -mcpu=cortex-a5 -c libpcsxcore/psxinterpreter-nano.c -o $@
libpcsxcore/database.o: $(DRC)drc.mk
plugins/dfxvideo/soft-nano.c: plugins/dfxvideo/soft.c $(PORT)/dither.patch
	patch -s -o $@ $< < $(PORT)/dither.patch
plugins/dfxvideo/gpulib_if-nano.c: plugins/dfxvideo/gpulib_if.c $(DRC)drc.mk
	perl -pe 's/^#include "soft\.c"/#include "soft-nano.c"/;' \
	    -e 's/^#include "prim\.c"/$$&\n#include "nano-gl-capture.h"/;' \
	    -e '$$c = 1 if /^void renderer_update_caches/; if ($$c && /^\{$$/) { $$_ .= "  nano_gl_vram_written(x, y, w, h);\n"; $$c = 0 }' \
	    -e 's/^    primTableJ\[cmd\]\(\(void \*\)list\);/    if (!nano_gl_capture(cmd, list)) primTableJ[cmd]((void *)list);/' $< > $@
plugins/dfxvideo/gpulib_if.o: plugins/dfxvideo/gpulib_if-nano.c plugins/dfxvideo/soft-nano.c $(PORT)/nano-gl-capture.h $(PORT)/nano-gl.h $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(PORT) -O2 -marm -mtune=cortex-a5 -c plugins/dfxvideo/gpulib_if-nano.c -o $@
libpcsxcore/sio-nano.c: libpcsxcore/sio.c $(PORT)/memory-card.patch
	patch -s -o $@ $< < $(PORT)/memory-card.patch
libpcsxcore/sio.o: libpcsxcore/sio-nano.c $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -c libpcsxcore/sio-nano.c -o $@
libpcsxcore/psxmem-nano.c: libpcsxcore/psxmem.c $(PORT)/main-ram.patch
	patch -s -o $@ $< < $(PORT)/main-ram.patch
libpcsxcore/psxmem.o: libpcsxcore/psxmem-nano.c $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -c libpcsxcore/psxmem-nano.c -o $@
plugins/dfsound/spu-nano.c: plugins/dfsound/spu.c $(PORT)/sound-ram.patch
	patch -s -o $@ $< < $(PORT)/sound-ram.patch
plugins/dfsound/spu.o: plugins/dfsound/spu-nano.c $(DRC)drc.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -c plugins/dfsound/spu-nano.c -o $@

ifneq ($(strip $(PAL_PAGE_MANIFEST)),)
libpcsxcore/psxinterpreter.o: CFLAGS += -DNANO_PAL_PAGES
libpcsxcore/psxinterpreter.o: $(PORT)/../native/pal/runtime.h
endif

# GCC drops __builtin___clear_cache on bare metal; call the NanoOS flush instead.
libpcsxcore/new_dynarec/new_dynarec.o: CFLAGS += -D__clear_cache=nano_clear_cache
libpcsxcore/new_dynarec/new_dynarec.o: $(DRC)drc.mk
