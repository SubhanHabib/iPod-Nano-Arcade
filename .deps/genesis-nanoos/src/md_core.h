/* The narrow interface between the NanoOS host and the PicoDrive glue library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { MD_UP = 1, MD_DOWN = 2, MD_LEFT = 4, MD_RIGHT = 8, MD_B = 16, MD_C = 32, MD_A = 64, MD_START = 128 };
const char *md_core_start(void *rom, size_t size);   /* rom from md_rom_buffer, raw file bytes */
void *md_rom_buffer(size_t size);                    /* PicoCartAlloc-shaped buffer, NULL if no memory */
void md_core_frame(unsigned pad);
const uint16_t *md_core_pixels(int view[4]);         /* 320x240 RGB565, pitch 320; view = left, top, width, lines */
unsigned md_core_period(void);
unsigned md_core_audio(int16_t *out, unsigned max, unsigned *rate);   /* drain stereo pairs */
uint8_t *md_core_save(uint32_t *size);
