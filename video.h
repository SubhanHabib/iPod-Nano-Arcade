#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The GL launcher owns the context and textures. Cores call these callbacks
   only inside its frame. Coordinates for UI pixels are physical panel pixels. */
typedef struct {
    void (*clear)(uint32_t argb);
    void (*dot)(int x, int y, uint32_t argb);
    void (*game)(const uint16_t *rgb565, int width, int height, int stride, int left, int out_width,
                 int out_height, bool landscape);
    // Automated runs provide one pad value per emulated update.
    unsigned (*benchmark_pad)(void);
    uint8_t test_mode;
} arcade_video_t;
enum { ARCADE_TEST_INTERPRETER = 1, ARCADE_TEST_LIBRARY = 2 };

extern const arcade_video_t *nano_video;
