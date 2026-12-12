NANOOS_DIR ?= ../NanoOS
APP_NAME   := ps1
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/ps1_main.c src/nano_ui.c src/ps1_gpu.c
# CLIENT_ASYNC: ring words for queuing the MBX tiles' triangle vertex words to the kernel's FIQ/DMA
# FIFO feeder instead of storing them with the CPU (GL2_CLIENT_ASYNC in the GL runtime, this app only;
# a tile that faults is redrawn once with it off, and it stays off). 0 = CPU FIFO stores (as before).
PS1_CLIENT_ASYNC ?= 0
ifneq ($(PS1_CLIENT_ASYNC),0)
APP_CPPFLAGS += -DGL2_CLIENT_ASYNC=$(PS1_CLIENT_ASYNC)u -DPS1GPU_CLIENT_ASYNC=1
endif
# FUSED: MBX triangles go to the GL runtime as short index lists, so it converts them on its fused
# short->native path (CLIENT_ASYNC needs that path). Empty = on with CLIENT_ASYNC; 0/1 forces it.
ifneq ($(PS1_FUSED),)
APP_CPPFLAGS += -DPS1GPU_FUSED=$(PS1_FUSED)
endif
ifdef PS1_FORCE_UNAI   # A/B: make PS1_FORCE_UNAI=1 draws with unai only (as renderer.txt = cpu)
APP_CPPFLAGS += -DPS1_FORCE_UNAI=1
endif
ifdef PS1_FORCE_GPU    # A/B: make PS1_FORCE_GPU=1 draws with the MBX only (as renderer.txt = gpu)
APP_CPPFLAGS += -DPS1_FORCE_GPU=1
endif
# unai GPU (ARM-tuned); ../nano-pcsx is the peops build
ifeq ($(DRC),1)
PCSX ?= $(abspath ../nano-pcsx-drc)
else
PCSX ?= $(abspath ../nano-pcsx-unai)
endif
CLIB := $(abspath ../nano-newlib/usr/lib/arm-none-eabi/newlib/thumb/nofp)
APP_LIBS   := build/engine/ps1glue.a
APP_LDLIBS := -Wl,--start-group build/engine/ps1glue.a $(PCSX)/nano-pcsx.a $(CLIB)/libm.a $(CLIB)/libc_nano.a -Wl,--end-group \
  -Wl,--defsym=_printf_float=0,--defsym=_scanf_float=0,--defsym=__call_exitprocs=0,--defsym=__exidx_start=0,--defsym=__exidx_end=0 \
  -Wl,--wrap=renderer_do_cmd_list,--wrap=GPUdmaChain,--wrap=SPUasync,--wrap=psxDma3,--wrap=psxDma0,--wrap=psxDma1,--wrap=psxDma2,--wrap=psxDma4,--wrap=psxDma6,--wrap=GPUwriteDataMem,--wrap=renderer_flush_queues,--wrap=renderer_update_caches,--wrap=renderer_sync_ecmds

ifeq ($(DRC),1)
APP_LDLIBS += -Wl,--defsym=_end=__bss_end
APP_LDLIBS += -Wl,--wrap=new_dyna_pcsx_mem_isolate   # glue.c: drop compiled code on PS1 icache flushes
endif
APP_LDLIBS += $(PS1_EXTRA_LD)   # test builds only (e.g. -Wl,--wrap=ndrc_get_addr_ht)

include $(NANOOS_DIR)/sdk/app.mk

build/engine/ps1glue.a: FORCE
	$(MAKE) -C engine -f engine.mk DRC=$(DRC)
FORCE:
