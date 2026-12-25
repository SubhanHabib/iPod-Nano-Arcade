/* The narrow interface between the NanoOS host and the snes9x2002 glue library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
/* SNES joypad bits as the core reads them */
enum { SN_R = 1 << 4, SN_L = 1 << 5, SN_X = 1 << 6, SN_A = 1 << 7, SN_RIGHT = 1 << 8, SN_LEFT = 1 << 9,
       SN_DOWN = 1 << 10, SN_UP = 1 << 11, SN_START = 1 << 12, SN_SELECT = 1 << 13, SN_Y = 1 << 14, SN_B = 1 << 15 };
const char *sn_core_init(void);                      /* allocate the core (before the cartridge) */
const char *sn_core_start(const void *file, size_t size);  /* copies the cartridge; caller may free file */
void sn_core_frame(unsigned pad, int render);       /* render 0: run the frame without drawing it */
const uint16_t *sn_core_pixels(int view[4]);         /* RGB565, pitch SN_PITCH; view = left, top, width, lines */
#define SN_PITCH 320
unsigned sn_core_period(void);                       /* microseconds per frame */
unsigned sn_core_audio(int16_t *out, unsigned max, unsigned *rate);   /* drain stereo pairs */
const char *sn_core_title(void);
uint8_t *sn_core_save(uint32_t *size);
