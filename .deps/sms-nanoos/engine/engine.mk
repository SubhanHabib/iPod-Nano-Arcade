root := $(abspath ../../..)
pico := $(root)/.deps/nano-picodrive-sms
out := $(abspath ../build-engine)
flags := -O2 -marm -mcpu=cortex-a5 -mfloat-abi=soft -mno-unaligned-access -mword-relocations -fno-jump-tables -fno-pic -ffunction-sections -fdata-sections -fno-common -fno-strict-aliasing \
  -I$(pico) -I$(pico)/zlib -isystem $(root)/.deps/nano-newlib/usr/include/newlib -include port.h \
  -DEMU_C68K -D_USE_DRZ80 -D_ASM_DRAW_C -D_ASM_MEMORY_C -D_ASM_YM2612_C -D_ASM_MISC_C -DNANO_PICODRIVE -DNDEBUG
$(out)/smsglue.a: $(out)/glue.o $(pico)/nano-picodrive-sms.a
	rm -f $@; arm-none-eabi-ar rcs $@ $(out)/glue.o
$(out)/glue.o: glue.c ../src/sms_core.h engine.mk
	@mkdir -p $(@D)
	arm-none-eabi-gcc -std=gnu11 $(flags) -c $< -o $@
$(pico)/nano-picodrive-sms.a: core.mk port.h
	$(MAKE) -C $(pico) -f $(abspath core.mk) NEWLIB=$(root)/.deps/nano-newlib/usr/include/newlib
