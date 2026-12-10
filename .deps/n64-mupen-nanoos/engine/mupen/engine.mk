# Mupen64Plus core (GPL-2.0, github.com/mupen64plus/mupen64plus-core eb40331) with the ARM
# new_dynarec, cxd4 RSP interpreter (CC0, mupen64plus-rsp-cxd4 2a4a300), and the rokuyon
# software RDP (GPL-3.0) for NanoOS. ARM mode -O2, VFP (softfp ABI), newlib headers.
root := $(abspath ../../../..)
mup := $(root)/.deps/nano-mupen64plus/mupen64plus-core/src
cxd := $(root)/.deps/nano-mupen64plus/mupen64plus-rsp-cxd4
newlib := $(root)/.deps/nano-newlib/usr/include/newlib
cxxinc := $(root)/build/nano-n64/headers/usr/include/newlib/c++/14.2.1
here := $(abspath .)
.DEFAULT_GOAL := all
out := $(abspath ../../build/engine)
TC_BITS ?= 22
arch := -marm -mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=softfp -mno-unaligned-access
common := -O2 $(arch) -mword-relocations -fno-pic -fno-jump-tables -ffunction-sections -fdata-sections \
  -fno-common -fno-strict-aliasing -fwrapv -DNDEBUG -DNANO_MUPEN -DNANO_TC_BITS=$(TC_BITS) \
  $(EXTRA)
cflags := -std=gnu11 $(common) -D__clear_cache=nano_clear_cache -Dexit=nano_mupen_exit -DNEW_DYNAREC=3 -DDYNAREC -DM64P_CORE_PROTOTYPES \
  -I$(here)/include -I$(mup) -I$(mup)/api -I$(mup)/../subprojects/md5 -I$(mup)/../subprojects/xxhash -I$(out)/asm -isystem$(newlib) \
  -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration
core := device/cart/cart.c device/cart/af_rtc.c device/cart/cart_rom.c device/cart/eeprom.c \
  device/cart/flashram.c device/cart/is_viewer.c device/cart/sram.c \
  device/controllers/game_controller.c device/controllers/vru_controller.c \
  device/controllers/paks/mempak.c device/controllers/paks/rumblepak.c \
  device/controllers/paks/transferpak.c device/dd/dd_controller.c device/dd/disk.c device/device.c \
  device/gb/gb_cart.c device/gb/mbc3_rtc.c device/gb/m64282fp.c device/memory/memory.c \
  device/pif/bootrom_hle.c device/pif/cic.c device/pif/n64_cic_nus_6105.c device/pif/pif.c \
  device/r4300/cached_interp.c device/r4300/cp0.c device/r4300/cp1.c device/r4300/cp2.c \
  device/r4300/idec.c device/r4300/interrupt.c device/r4300/pure_interp.c device/r4300/r4300_core.c \
  device/r4300/tlb.c device/rcp/ai/ai_controller.c device/rcp/mi/mi_controller.c \
  device/rcp/pi/pi_controller.c device/rcp/rdp/fb.c device/rcp/rdp/rdp_core.c \
  device/rcp/ri/ri_controller.c device/rcp/rsp/rsp_core.c device/rcp/si/si_controller.c \
  device/rcp/vi/vi_controller.c device/rdram/rdram.c device/r4300/new_dynarec/new_dynarec.c
# cxd4 uses uint32_t (long on newlib) where the plugin API has unsigned int: same ABI
rspflags := -U__UINT32_TYPE__ -D__UINT32_TYPE__="unsigned int" -U__INT32_TYPE__ -D__INT32_TYPE__=int -Wno-incompatible-pointer-types
rsp := su.c vu/add.c vu/divide.c vu/logical.c vu/multiply.c vu/select.c vu/vu.c
core_o := $(addprefix $(out)/core/,$(core:.c=.o)) $(out)/core/linkage_arm.o
rsp_o := $(addprefix $(out)/rsp/,$(rsp:.c=.o))
glue_o := $(out)/glue/nano_mupen.o $(out)/glue/nano_rsp.o $(out)/glue/rdp.o $(out)/glue/rdp_glue.o
# GPU path: gles2n64 (GPL-2.0, github.com/ricrpi/mupen64plus-video-gles2n64) on NanoOS's GLES2 (MBX).
# Its display-list HLE replaces the RSP for graphics tasks; drawing goes through gl/nano_ogl.cpp.
g2n := $(root)/.deps/nano-mupen64plus/mupen64plus-video-gles2n64/src
nanogl := $(root)/.deps/NanoOS/runtime/gl2
# the GL runtime limits: the app's Makefile passes the same list to the SDK's GL objects
GL2DEFS ?= -DGL2_MAX_TEXTURES=420 -DGL2_TEXTURE_SLOT_BYTES=65536u -DGL2_TEXTURE_ARENA_BYTES=12058624u -DGL2_MAX_TEXTURE_SIZE=256 -DGL2_MAX_PROGRAMS=5 \
  -DGL2_MAX_SHADERS=6 -DGL2_SHADER_SOURCE_BYTES=1024 -DGL2_FBO_SOFT_SIZE=16 -DGL2_BUFFER_BYTES=4096 -DGL2_MAX_BUFFERS=2
gl_src := 2xSAI.cpp 3DMath.cpp CRC.cpp DepthBuffer.cpp F3D.cpp F3DCBFD.cpp F3DDKR.cpp F3DEX.cpp F3DEX2.cpp \
  F3DPD.cpp F3DWRUS.cpp GBI.cpp L3D.cpp L3DEX.cpp L3DEX2.cpp N64.cpp RDP.cpp RSP.cpp S2DEX.cpp S2DEX2.cpp \
  Textures.cpp VI.cpp gDP.cpp gSP.cpp
gl_o := $(addprefix $(out)/gl/,$(gl_src:.cpp=.o)) $(out)/gl/nano_ogl.o
glflags := -std=gnu++11 $(common) -fno-exceptions -fno-rtti -fno-threadsafe-statics -Wno-narrowing -Wno-write-strings \
  -ffast-math $(GL2DEFS) -DDMEM=g2n_DMEM -DIMEM=g2n_IMEM -DNANO_GL -D__CRC_OPT -D__HASHMAP_OPT -D__TRIBUFFER_OPT -D__VEC4_OPT -I$(here)/gl/include -I$(here)/gl -I$(g2n) -I$(mup)/api \
  -I$(nanogl)/std -isystem$(cxxinc) -isystem$(cxxinc)/arm-none-eabi -isystem$(newlib)
$(out)/gl/%.o: $(g2n)/%.cpp $(wildcard gl/*.h) engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ $(glflags) -c $< -o $@
$(out)/gl/nano_ogl.o: gl/nano_ogl.cpp $(wildcard gl/*.h) engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ $(glflags) -c $< -o $@
GL ?= 0
ifeq ($(GL),1)
gl_lib := $(gl_o)
cflags += -DNANO_GL
endif
all: $(out)/n64core.a
$(out)/n64core.a: $(core_o) $(rsp_o) $(glue_o) $(gl_lib)
	rm -f $@; arm-none-eabi-ar rcs $@ $^
$(out)/asm/asm_defines_gas.h: $(mup)/asm_defines/asm_defines.c engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(cflags) -c $< -o $(out)/asm/asm_defines.o
	rm -f $(@D)/asm_defines_*.h; bash $(mup)/../tools/gen_asm_script.sh $(@D) $(out)/asm/asm_defines.o
$(out)/core/linkage_arm.o: $(mup)/device/r4300/new_dynarec/arm/linkage_arm.S $(out)/asm/asm_defines_gas.h
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(cflags) -c $< -o $@
$(out)/core/%.o: $(mup)/%.c $(out)/asm/asm_defines_gas.h engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(cflags) -c $< -o $@
$(out)/rsp/%.o: $(cxd)/%.c engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(common) $(rspflags) -DM64P_PLUGIN_API -I$(cxd) -I$(mup)/api -isystem$(newlib) -c $< -o $@
$(out)/glue/nano_rsp.o: nano_rsp.c engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(common) $(rspflags) -DM64P_PLUGIN_API -I$(cxd) -I$(mup)/api -isystem$(newlib) -c $< -o $@
$(out)/glue/nano_mupen.o: nano_mupen.c port.h engine.mk $(out)/asm/asm_defines_gas.h
	@mkdir -p $(@D)
	arm-none-eabi-gcc $(cflags) -c $< -o $@
$(out)/glue/rdp.o: rdp/rdp.cpp $(wildcard rdp/*.h) engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=c++17 $(common) -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics \
	  -DLOG_LEVEL=0 -I$(here)/rdp -isystem$(cxxinc) -isystem$(cxxinc)/arm-none-eabi -isystem$(newlib) -c $< -o $@
$(out)/glue/rdp_glue.o: rdp/rdp_glue.cpp $(wildcard rdp/*.h) engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=c++17 $(common) -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics \
	  -DLOG_LEVEL=0 -I$(here)/rdp -isystem$(cxxinc) -isystem$(cxxinc)/arm-none-eabi -isystem$(newlib) -c $< -o $@
