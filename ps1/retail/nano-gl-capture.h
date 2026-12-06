/* Opt-in GL triangle test (/Data/PS1/gl-triangles.txt).
   Included by the dfxvideo plugin after prim.c. Drawing commands are recorded
   as untextured flat or Gouraud triangles instead of being rasterized; state
   commands still run. Textures, blending, lines and masks are ignored. */
#pragma once
#include "nano-gl.h"

static nano_gl_vertex_t *nano_gl_cur;
static int nano_gl_cur_n;

static inline int nano_gl_coord(uint32_t xy, int shift, int offset) {
 return (((int)(xy >> shift) << 21) >> 21) + offset;
}
static inline void nano_gl_put(int x, int y, uint32_t c) {
 nano_gl_vertex_t *v = &nano_gl_cur[nano_gl_cur_n++];
 v->x = x; v->y = y;
 v->r = c; v->g = c >> 8; v->b = c >> 16; v->a = 255;
}
static void nano_gl_quad(int x0, int y0, int x1, int y1, uint32_t c) {
 if (nano_gl_cur_n + 6 > NANO_GL_MAX_VERTICES) return;
 nano_gl_put(x0, y0, c); nano_gl_put(x1, y0, c); nano_gl_put(x0, y1, c);
 nano_gl_put(x1, y0, c); nano_gl_put(x1, y1, c); nano_gl_put(x0, y1, c);
}
/* Returns 1 when the command was recorded (the software rasterizer is skipped). */
static int nano_gl_capture(unsigned cmd, const uint32_t *list) {
 if (!nano_gl_mode) return 0;
 if (!nano_gl_cur) nano_gl_cur = nano_gl_buffer();
 uint32_t c0 = GETLE32(&list[0]) & 0xffffff;
 int ox = PSXDisplay.DrawOffset.x, oy = PSXDisplay.DrawOffset.y;
 if (cmd == 0x02) {
  uint32_t a = GETLE32(&list[1]), b = GETLE32(&list[2]);
  int x = a & 0x3f0, y = (a >> 16) & 0x1ff;
  int w = ((b & 0x3ff) + 15) & ~15, h = (b >> 16) & 0x1ff;
  nano_gl_quad(x, y, x + w, y + h, c0);
  return 1;
 }
 if (cmd >= 0x20 && cmd < 0x40) {
  int gouraud = cmd & 0x10, quad = cmd & 0x08, textured = cmd & 0x04, n = quad ? 4 : 3, idx = 1;
  if (textured && (cmd & 1)) c0 = 0x808080;
  int x[4], y[4]; uint32_t col[4];
  for (int i = 0; i < n; ++i) {
   col[i] = gouraud && i ? GETLE32(&list[idx++]) & 0xffffff : c0;
   uint32_t xy = GETLE32(&list[idx++]);
   x[i] = nano_gl_coord(xy, 0, ox);
   y[i] = nano_gl_coord(xy, 16, oy);
   if (textured) ++idx;
  }
  if (nano_gl_cur_n + 6 > NANO_GL_MAX_VERTICES) return 1;
  for (int i = 0; i < 3; ++i) nano_gl_put(x[i], y[i], col[i]);
  if (quad) {
   static const int second[3] = {1, 3, 2};
   for (int i = 0; i < 3; ++i) nano_gl_put(x[second[i]], y[second[i]], col[second[i]]);
  }
  return 1;
 }
 if (cmd >= 0x40 && cmd < 0x60) return 1; /* lines are not drawn in this test */
 if (cmd >= 0x60 && cmd < 0x80) {
  uint32_t xy = GETLE32(&list[1]);
  int x = nano_gl_coord(xy, 0, ox), y = nano_gl_coord(xy, 16, oy), w, h;
  if ((cmd & 4) && (cmd & 1)) c0 = 0x808080;
  switch (cmd & 0x18) {
   case 0x00: { uint32_t s = GETLE32(&list[(cmd & 4) ? 3 : 2]); w = s & 0x3ff; h = (s >> 16) & 0x1ff; break; }
   case 0x08: w = h = 1; break;
   case 0x10: w = h = 8; break;
   default: w = h = 16; break;
  }
  nano_gl_quad(x, y, x + w, y + h, c0);
  return 1;
 }
 return 0;
}
/* Called when the PS1 shows a new picture: publish this frame's triangles. */
void nano_gl_flip(void) {
 if (!nano_gl_cur) nano_gl_cur = nano_gl_buffer();
 int sx = gpu.screen.src_x, sy = gpu.screen.src_y, sw = gpu.screen.hres, sh = gpu.screen.vres;
 nano_gl_vertex_t *out = nano_gl_cur + NANO_GL_MAX_VERTICES;
 int n = 0;
 for (int i = 0; i + 3 <= nano_gl_cur_n; i += 3) {
  const nano_gl_vertex_t *t = nano_gl_cur + i;
  int x0 = t[0].x, x1 = t[0].x, y0 = t[0].y, y1 = t[0].y;
  for (int k = 1; k < 3; ++k) {
   if (t[k].x < x0) x0 = t[k].x; if (t[k].x > x1) x1 = t[k].x;
   if (t[k].y < y0) y0 = t[k].y; if (t[k].y > y1) y1 = t[k].y;
  }
  if (x1 < sx || y1 < sy || x0 >= sx + sw || y0 >= sy + sh) continue;
  memcpy(out + n, t, 3 * sizeof(*t));
  n += 3;
 }
 nano_gl_frame.vertices = out;
 nano_gl_frame.count = n;
 nano_gl_frame.x = sx; nano_gl_frame.y = sy; nano_gl_frame.w = sw; nano_gl_frame.h = sh;
 ++nano_gl_frame.serial;
 nano_gl_cur_n = 0;
}
