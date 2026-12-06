#pragma once
#include <stdint.h>
/* Shared between the PCSX GPU plugin, the bridge and the PS1 screen code. */
typedef struct { int16_t x, y; uint8_t r, g, b, a; } nano_gl_vertex_t;
/* Two halves of the 150 KiB picture buffer, which GL mode does not use. */
enum { NANO_GL_MAX_VERTICES = 320 * 240 * 2 / 2 / sizeof(nano_gl_vertex_t) / 3 * 3 };
extern int nano_gl_mode;
nano_gl_vertex_t *nano_gl_buffer(void);
void nano_gl_flip(void);
extern struct nano_gl_frame {
    const nano_gl_vertex_t *vertices;
    int count, x, y, w, h;
    unsigned serial;
} nano_gl_frame;
