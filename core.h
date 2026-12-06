#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
enum {
    UP = 1,
    DOWN = 2,
    LEFT = 4,
    RIGHT = 8,
    B = 16,
    A = 32,
    SELECT = 64,
    START = 128,
    R = 256,
    L = 512,
    TURN = 1024,
    SAVE = 2048,
    PS_CROSS = A,
    PS_SQUARE = B,
    PS_L1 = L,
    PS_R1 = R,
    PS_TRIANGLE = 1u << 12,
    PS_CIRCLE = 1u << 13,
    PS_L2 = 1u << 14,
    PS_R2 = 1u << 15
};
extern const unsigned screen_width, screen_height, stride;
extern const bool shoulders;
#ifdef NANO_PS1_DISC
extern bool ps1_demo;
unsigned retail_period(void);
int nano_frame_pending(void);
bool retail_has_picture(void);
unsigned retail_video_frames(void);
void retail_frame_complete(bool redrawn);
#else
extern const bool ps1_demo;
#endif
const char *core_start(void);
bool core_frame(unsigned keys);
const uint16_t *core_pixels(void);
uint8_t *core_battery(size_t *size);
const char *load_cart(const char *path, const uint8_t *fallback, size_t fallback_size, size_t min, size_t max,
                      uint8_t **out, size_t *length, size_t *capacity);
void battery_open(void);
bool battery_write(void);
#ifdef __cplusplus
}
#endif
