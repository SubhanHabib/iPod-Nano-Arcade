#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern uint8_t nano_zero[4096];
uint8_t *nano_ram(uint32_t address, size_t bytes, bool write);
uint8_t *nano_rom(uint32_t address, size_t bytes);
void nano_scanout(uint32_t control, uint32_t origin, uint32_t stride, uint32_t width, uint32_t height);
extern "C" {
#endif
void *n64_alloc(unsigned size);
void n64_free(void *p);
unsigned n64_cart_size(void);
bool n64_read_at(unsigned offset, void* dest, unsigned bytes);
int n64_open(void);
void n64_step(unsigned cycles);
void n64_keys(unsigned buttons, int x, int y);
void n64_close(void);
extern unsigned n64_frames, n64_bank_count, n64_error;
#ifdef XTEINK_N64
extern uint16_t *n64_picture;
#else
extern uint16_t n64_picture[320 * 240];
#endif
#ifdef __cplusplus
}
#endif
