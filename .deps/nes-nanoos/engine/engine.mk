# QuickNES core + glue for NanoOS: newlib headers, ARM mode, soft float (links with the Thumb app).
root := $(abspath ../../..)
qn := $(root)/.deps/nano-quicknes/nes_emu
out := $(abspath ../build/engine)
flags := -O2 -marm -mcpu=cortex-a5 -mfloat-abi=soft -mno-unaligned-access -mword-relocations -fno-jump-tables -fno-pic -ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing \
  -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -w \
  -I$(qn) -I$(abspath shim) -isystem $(root)/.deps/nano-newlib/usr/include/newlib -DNDEBUG -D__LIBRETRO__
srcs := abstract_file apu_state Blip_Buffer Effects_Buffer Multi_Buffer Nes_Apu Nes_Buffer Nes_Cart Nes_Core Nes_Cpu \
  nes_data Nes_Effects_Buffer Nes_Emu Nes_File Nes_Fme7_Apu Nes_Mapper Nes_Vrc7 emu2413 emu2413_state Nes_Namco_Apu \
  Nes_Oscs Nes_Ppu Nes_Ppu_Impl Nes_Ppu_Rendering Nes_State nes_util Nes_Vrc6_Apu Data_Reader
objs := $(addprefix $(out)/qn_,$(addsuffix .o,$(srcs))) $(out)/glue.o
$(out)/nesglue.a: $(objs)
	rm -f $@; arm-none-eabi-ar rcs $@ $^
$(out)/qn_%.o: $(qn)/%.cpp engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=gnu++11 $(flags) -c $< -o $@
$(out)/glue.o: glue.cpp ../src/nes_core.h engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-g++ -std=gnu++11 $(flags) -c $< -o $@
