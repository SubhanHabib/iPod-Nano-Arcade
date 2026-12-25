/* The narrow interface between the NanoOS host and the gpSP engine library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { GBA_UP = 1, GBA_DOWN = 2, GBA_LEFT = 4, GBA_RIGHT = 8, GBA_B = 16, GBA_A = 32,
       GBA_SELECT = 64, GBA_START = 128, GBA_R = 256, GBA_L = 512 };
#define GBA_W 240
#define GBA_H 160
/* engine */
const char *gba_core_start(size_t rom_size, int use_dynarec);
/* runs one frame; samples: interleaved stereo s16, *got pairs at *rate Hz. 0 = cartridge read failed */
int gba_core_frame(unsigned pad, int16_t *samples, unsigned max_frames, unsigned *got, unsigned *rate);
const uint16_t *gba_core_pixels(void);   /* 240x160 RGB565, pitch 240 */
void gba_core_state(uint32_t out[6]);    /* pc, cpsr, cache syncs, rom/ram jit fill, ROM pages */
/* host */
int gba_host_cart_read(size_t offset, void *dest, size_t length);   /* 1 = ok */
void *nano_gpsp_alloc(size_t bytes);
void nano_gpsp_free(void *p);
uint8_t *gba_core_save(uint32_t loaded, uint32_t *size);   /* 0 bytes until the save type is known */
void gba_core_save_place(const uint8_t *data, uint32_t size);
