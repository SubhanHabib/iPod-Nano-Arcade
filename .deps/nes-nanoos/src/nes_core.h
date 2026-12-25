/* The narrow interface between the NanoOS host and the QuickNES glue library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { NES_A = 1, NES_B = 2, NES_SELECT = 4, NES_START = 8, NES_UP = 16, NES_DOWN = 32, NES_LEFT = 64, NES_RIGHT = 128 };
const char *nes_core_start(const void *rom, size_t size);   /* raw .nes bytes (iNES header); copied */
void nes_core_frame(unsigned pad);
/* 256x240 8-bit palette indices, `pitch` bytes per row; palette is 256 ARGB words */
const uint8_t *nes_core_pixels(long *pitch);
const uint32_t *nes_core_palette(void);
unsigned nes_core_period(void);                              /* microseconds per frame */
unsigned nes_core_audio(int16_t *out, unsigned max, unsigned *rate);   /* drain stereo pairs */
unsigned nes_core_info(unsigned what);                       /* 0 mapper, 1 prg bytes, 2 chr bytes, 3 cpu errors */
uint8_t *nes_core_save(uint32_t *size);                     /* battery RAM, 0 bytes without one */
#ifdef __cplusplus
}
#endif
