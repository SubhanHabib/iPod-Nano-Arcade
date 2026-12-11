NANOOS_DIR ?= ../NanoOS
APP_NAME   := ps1
APP_USE_LIBC := 1
APP_CFLAGS := -O2 -Wno-unused-parameter
APP_CPPFLAGS += -I$(abspath ../nano-gamekit)   # game kit: controls, portrait, pause menu
APP_SRCS   := src/ps1_main.c src/nano_ui.c src/ps1_gpu.c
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
  -Wl,--wrap=renderer_do_cmd_list,--wrap=GPUdmaChain,--wrap=SPUasync,--wrap=psxDma3,--wrap=GPUwriteDataMem,--wrap=renderer_flush_queues,--wrap=renderer_update_caches,--wrap=renderer_sync_ecmds

ifeq ($(DRC),1)
APP_LDLIBS += -Wl,--defsym=_end=__bss_end
APP_LDLIBS += -Wl,--wrap=new_dyna_pcsx_mem_isolate   # glue.c: drop compiled code on PS1 icache flushes
endif
APP_LDLIBS += $(PS1_EXTRA_LD)   # test builds only (e.g. -Wl,--wrap=ndrc_get_addr_ht)

include $(NANOOS_DIR)/sdk/app.mk

build/engine/ps1glue.a: FORCE
	$(MAKE) -C engine -f engine.mk DRC=$(DRC)
FORCE:
