/* The narrow interface between the NanoOS host and the PicoDrive Master System / Game Gear glue. */
#pragma once
#include <stddef.h>
#include <stdint.h>
/* PicoDrive's pad bits: 1 = button 1, 2 = button 2, START = Pause (SMS) or Start (Game Gear) */
enum { SMS_UP = 1, SMS_DOWN = 2, SMS_LEFT = 4, SMS_RIGHT = 8, SMS_1 = 16, SMS_2 = 32, SMS_START = 128 };
void *sms_rom_buffer(size_t size);                          /* NULL if no memory */
const char *sms_core_start(void *rom, size_t size, int gg);  /* rom from sms_rom_buffer, raw file bytes */
void sms_core_frame(unsigned pad);
const uint16_t *sms_core_pixels(int view[4]);               /* RGB565, pitch 320; view = left, top, width, lines */
unsigned sms_core_period(void);                             /* microseconds per frame */
unsigned sms_core_audio(int16_t *out, unsigned max, unsigned *rate);   /* drain stereo pairs */
uint8_t *sms_core_save(uint32_t *size);
