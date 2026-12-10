# Walnut-CGB (MIT, .deps/walnut-cgb) + MiniGB APU for NanoOS: ARM code, soft float, newlib headers.
# The Arcade Pocket core's stat-write.patch (Road Rash STAT interrupt) and ly153.patch (line-153 LY=0
# quirk; Tomb Raider hi-colour stills) are applied to a build copy.
root := $(abspath ../../..)
walnut := $(root)/.deps/walnut-cgb
apu := $(walnut)/examples/sdl2/minigb_apu
out := $(abspath ../build/engine)
flags := -O2 -marm -mcpu=cortex-a5 -mfloat-abi=soft -mno-unaligned-access -mword-relocations -fno-jump-tables -fno-pic \
  -ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing -ffreestanding \
  -isystem $(root)/.deps/nano-newlib/usr/include/newlib -I$(out)/walnut -I$(apu) \
  -DMINIGB_APU_AUDIO_FORMAT_S16SYS -DNDEBUG
$(out)/gbcore.a: $(out)/glue.o $(out)/minigb_apu.o
	rm -f $@; arm-none-eabi-ar rcs $@ $^
$(out)/walnut/walnut_cgb.h: $(walnut)/walnut_cgb.h stat-write.patch ly153.patch
	@mkdir -p $(@D)
	tr -d '\r' < $< > $@.tmp
	patch -s $@.tmp < stat-write.patch && patch -s $@.tmp < ly153.patch && mv $@.tmp $@
$(out)/glue.o: glue.c ../src/gb_core.h engine.mk $(out)/walnut/walnut_cgb.h
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -c $< -o $@
$(out)/minigb_apu.o: $(apu)/minigb_apu.c engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -c $< -o $@
