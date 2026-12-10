/* The narrow interface between the NanoOS host and the Walnut-CGB glue library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
/* Game Boy joypad bits (Walnut JOYPAD_*), set = pressed */
enum { GB_A = 0x01, GB_B = 0x02, GB_SELECT = 0x04, GB_START = 0x08,
       GB_RIGHT = 0x10, GB_LEFT = 0x20, GB_UP = 0x40, GB_DOWN = 0x80 };
#define GB_W 160
#define GB_H 144
/* rom stays owned by the caller for the whole session; NULL or an error text */
const char *gb_core_start(const uint8_t *rom, size_t size);
int gb_core_is_color(void);
unsigned gb_core_frame(unsigned pad);          /* runs one frame; returns nonzero after a core fault */
/* the picture as 0xffRRGGBB, column-major: pixel (x, y) is p[x * GB_H + y] */
const uint32_t *gb_core_pixels(void);
/* stereo s16 pairs for the frame just run */
const int16_t *gb_core_audio(unsigned *frames, unsigned *rate);
/* battery RAM */
uint8_t *gb_core_ram(size_t *size);
int gb_core_has_battery(void);
int gb_core_ram_dirty(void);
void gb_core_ram_clean(void);
#define GB_PERIOD_US 16742u                     /* 70224 / 4194304 s */
