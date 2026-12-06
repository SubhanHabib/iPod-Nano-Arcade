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
    /* Optional: untextured triangles (int16 x, y; uint8 r, g, b, a per vertex) in
       source coordinates; the source rectangle maps onto the game area. */
    void (*triangles)(const void *vertices, int count, int src_x, int src_y, int src_w, int src_h,
                      int left, int out_width, int out_height, bool landscape);
} arcade_video_t;
enum { ARCADE_TEST_INTERPRETER = 1, ARCADE_TEST_LIBRARY = 2 };

extern const arcade_video_t *nano_video;
