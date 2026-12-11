#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The GL launcher owns the context and textures. Cores call these callbacks
   only inside its frame. Coordinates for UI pixels are physical panel pixels. */
/* GL primitive lists. Equal key and version name the same texels. Batch keys: bits 0-21
   name a texture (equal key and version = same texels), then the flags below. */
/* Vertex x, y are pixels plus ARCADE_GL_ORIGIN, so they are never negative. */
enum { ARCADE_GL_ORIGIN = 1024 };
typedef struct { int16_t x, y; uint8_t r, g, b, a; int16_t u, v; } arcade_gl_vertex_t;
typedef struct { uint32_t key, version; uint16_t first, count; } arcade_gl_batch_t;
enum {
    ARCADE_GL_TEXTURE_MASK = (1u << 22) - 1,
    ARCADE_GL_TEXTURED = 1u << 22, ARCADE_GL_RAW = 1u << 23, ARCADE_GL_SEMI = 1u << 24,
    ARCADE_GL_MODE_SHIFT = 25, /* 0: B/2+F/2, 1: B+F, 2: B-F, 3: B+F/4 */
};
/* Returns size x size (at most 128) RGBA8888 texels for a batch's key and
   version; valid until the next call. u, v are texels within that square. */
typedef const uint32_t *arcade_gl_texels_t(uint32_t key, uint32_t version, int *size);
typedef struct {
    void (*clear)(uint32_t argb);
    void (*dot)(int x, int y, uint32_t argb);
    void (*game)(const uint16_t *rgb565, int width, int height, int stride, int left, int out_width,
                 int out_height, bool landscape);
    // Automated runs provide one pad value per emulated update.
    unsigned (*benchmark_pad)(void);
    uint8_t test_mode;
    /* Optional (PS1 GL renderer): primitive lists in source coordinates; the
       source rectangle maps onto the game area. See arcade_gl_batch_t. */
    void (*primitives)(const arcade_gl_vertex_t *vertices, const arcade_gl_batch_t *batches, int batch_count,
                       arcade_gl_texels_t *texels, int src_x, int src_y, int src_w, int src_h, int left,
                       int out_width, int out_height, bool landscape);
    /* Optional: time the core spent outside emulation, for frame-timing.txt. */
    void (*add_time)(int kind, uint32_t us);
} arcade_video_t;
enum { ARCADE_TIME_DISC };
enum { ARCADE_TEST_INTERPRETER = 1, ARCADE_TEST_LIBRARY = 2 };

extern const arcade_video_t *nano_video;
