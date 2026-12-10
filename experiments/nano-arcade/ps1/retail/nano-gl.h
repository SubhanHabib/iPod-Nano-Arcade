#pragma once
#include <stdint.h>
#include "../../video.h"
/* Shared between the PCSX GPU plugin, the bridge and the PS1 screen code. */
typedef arcade_gl_vertex_t nano_gl_vertex_t;
typedef arcade_gl_batch_t nano_gl_batch_t;
/* Each half of the 150 KiB picture buffer (unused in GL mode) holds
   vertices: the core captures into the first while the second is shown.
   The batch tables come from nano_gl_batch_table. */
enum {
    NANO_GL_HALF = 320 * 240 * 2 / 2,
    NANO_GL_MAX_BATCHES = 1024,
    NANO_GL_MAX_VERTICES = NANO_GL_HALF / sizeof(nano_gl_vertex_t) / 3 * 3,
};
extern int nano_gl_mode;
void *nano_gl_buffer(void);
nano_gl_batch_t *nano_gl_batch_table(int shown); /* NANO_GL_MAX_BATCHES entries */
uint32_t *nano_gl_scratch(void); /* 128 KiB, texture conversion */
void nano_gl_flip(void);
const uint32_t *nano_gl_texels(uint32_t key, uint32_t version, int *size);
extern struct nano_gl_frame {
    const nano_gl_vertex_t *vertices;
    const nano_gl_batch_t *batches;
    int batch_count, count, x, y, w, h;
    unsigned serial, uploads, upload_bytes;
} nano_gl_frame;
