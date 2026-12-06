/* Opt-in GL renderer (/Data/PS1/gl-triangles.txt).
   Included by the dfxvideo plugin after prim.c. Drawing commands become GL
   primitive batches instead of being rasterized into VRAM; state commands,
   VRAM uploads, copies and reads still run in software. Textures are converted
   from VRAM when drawn and cached by page, CLUT and a VRAM write version.
   Not emulated: lines, texture windows, mask bits, dithering, per-texel
   semi-transparency (the whole primitive blends), sprite flips, and drawing
   into VRAM that is later used as a texture. */
#pragma once
#include "nano-gl.h"

static nano_gl_vertex_t *nano_gl_cur;
static nano_gl_batch_t *nano_gl_cur_batches;
static int nano_gl_cur_n, nano_gl_cur_b;
static uint16_t nano_gl_page_gen[32]; /* 16 x 2 pages of 64 x 256 VRAM pixels */

static void nano_gl_setup(void) {
 nano_gl_cur_batches = nano_gl_batch_table(0);
 nano_gl_cur = nano_gl_buffer();
}

/* Called by gpulib after every VRAM upload or copy. */
static void nano_gl_vram_written(int x, int y, int w, int h) {
 if (w <= 0 || h <= 0) return;
 int y0 = y & 511, y1 = y0 + h - 1;
 int pages_x = w >= 1024 ? 16 : ((x & 1023) + w - 1) / 64 - (x & 1023) / 64 + 1;
 if (pages_x > 16) pages_x = 16;
 for (int py = y0 >> 8; py <= y1 >> 8; ++py)
  for (int i = 0; i < pages_x; ++i)
   ++nano_gl_page_gen[(py & 1) * 16 + (((x & 1023) / 64 + i) & 15)];
}

static uint32_t nano_gl_version(uint32_t key) {
 int px = key & 15, py = key >> 4 & 1, depth = key >> 5 & 3;
 uint32_t v = 0;
 for (int i = 0; i < (1 << depth); ++i) v = v * 31 + nano_gl_page_gen[py * 16 + ((px + i) & 15)];
 if (depth < 2) {
  int cx = (key >> 7 & 63) * 16, cy = key >> 13 & 511, n = depth ? 256 : 16;
  v = v * 31 + nano_gl_page_gen[(cy >> 8) * 16 + (cx >> 6)];
  v = v * 31 + nano_gl_page_gen[(cy >> 8) * 16 + (((cx + n - 1) >> 6) & 15)];
 }
 return v;
}

static uint32_t nano_gl_key(int textured, int raw, int semi, uint32_t tpage, uint32_t clut) {
 uint32_t k = semi ? ARCADE_GL_SEMI | (tpage >> 5 & 3) << ARCADE_GL_MODE_SHIFT : 0;
 if (!textured) return k;
 uint32_t depth = tpage >> 7 & 3;
 if (depth == 3) depth = 2;
 k |= ARCADE_GL_TEXTURED | (raw ? ARCADE_GL_RAW : 0) | (tpage & 15) | (tpage >> 4 & 1) << 4 | depth << 5;
 if (depth < 2) k |= (clut & 0x7fff) << 7;
 return k;
}

/* Starts or continues a batch; 0 when the batch table is full. */
/* Textures are the smallest square (32 to 256 texels) holding a
   primitive's texels, starting on a 16-texel boundary;
   block = size code << 8 | x / 16 << 4 | y / 16, kept in the version's
   top 10 bits. */
static int nano_gl_begin(uint32_t key, unsigned block) {
 uint32_t version = (key & ARCADE_GL_TEXTURED) ? (nano_gl_version(key) & 0x3fffff) | block << 22 : 0;
 if (nano_gl_cur_b) {
  nano_gl_batch_t *b = &nano_gl_cur_batches[nano_gl_cur_b - 1];
  if (b->key == key && b->version == version) return 1;
 }
 if (nano_gl_cur_b == NANO_GL_MAX_BATCHES) return 0;
 nano_gl_batch_t *b = &nano_gl_cur_batches[nano_gl_cur_b++];
 b->key = key; b->version = version; b->first = nano_gl_cur_n; b->count = 0;
 return 1;
}

static inline int nano_gl_coord(uint32_t xy, int shift, int offset) {
 return (((int)(xy >> shift) << 21) >> 21) + offset;
}
static inline uint8_t nano_gl_double(unsigned c) { return c >= 128 ? 255 : c * 2; }
static void nano_gl_put(uint32_t key, int x, int y, uint32_t c, int u, int v) {
 nano_gl_vertex_t *p = &nano_gl_cur[nano_gl_cur_n++];
 p->x = x; p->y = y; p->u = u; p->v = v;
 if (key & ARCADE_GL_RAW) p->r = p->g = p->b = 255;
 else if (key & ARCADE_GL_TEXTURED) { /* PS1 0x80 = unmodulated; GL MODULATE has 255 */
  p->r = nano_gl_double(c & 255); p->g = nano_gl_double(c >> 8 & 255); p->b = nano_gl_double(c >> 16 & 255);
 } else { p->r = c; p->g = c >> 8; p->b = c >> 16; }
 unsigned mode = key >> ARCADE_GL_MODE_SHIFT & 3;
 p->a = !(key & ARCADE_GL_SEMI) ? 255 : mode == 0 ? 128 : mode == 3 ? 64 : 255;
 ++nano_gl_cur_batches[nano_gl_cur_b - 1].count;
}
/* Picks the block for a texel range and moves u, v into it. */
static unsigned nano_gl_block(int umin, int umax, int vmin, int vmax, int *du, int *dv) {
 int ou = umin & ~15, ov = vmin & ~15, extent = umax - ou > vmax - ov ? umax - ou : vmax - ov;
 for (int code = 3; code > 0; --code)
  if (extent < 256 >> code) {
   *du = ou; *dv = ov;
   return code << 8 | ou >> 4 << 4 | ov >> 4;
  }
 *du = *dv = 0;
 return 0; /* code 0: the whole 256 x 256 page */
}
static void nano_gl_rect(uint32_t key, int x0, int y0, int x1, int y1, uint32_t c, int u0, int v0) {
 int u1 = u0 + (x1 - x0), v1 = v0 + (y1 - y0), du = 0, dv = 0;
 unsigned block = (key & ARCADE_GL_TEXTURED) ? nano_gl_block(u0, u1 - 1, v0, v1 - 1, &du, &dv) : 0;
 if (nano_gl_cur_n + 6 > NANO_GL_MAX_VERTICES || !nano_gl_begin(key, block)) return;
 u0 -= du; u1 -= du; v0 -= dv; v1 -= dv;
 nano_gl_put(key, x0, y0, c, u0, v0); nano_gl_put(key, x1, y0, c, u1, v0); nano_gl_put(key, x0, y1, c, u0, v1);
 nano_gl_put(key, x1, y0, c, u1, v0); nano_gl_put(key, x1, y1, c, u1, v1); nano_gl_put(key, x0, y1, c, u0, v1);
}

/* Returns 1 when the command was recorded (the software rasterizer is skipped). */
static int nano_gl_capture(unsigned cmd, const uint32_t *list) {
 if (!nano_gl_mode) return 0;
 if (!nano_gl_cur) nano_gl_setup();
 uint32_t c0 = GETLE32(&list[0]) & 0xffffff;
 /* Coordinates are kept relative to the drawing area, which games move
    between front and back buffers; the frame is shown from its origin. */
 int ox = PSXDisplay.DrawOffset.x - drawX, oy = PSXDisplay.DrawOffset.y - drawY;
 if (cmd == 0x02) {
  uint32_t a = GETLE32(&list[1]), b = GETLE32(&list[2]);
  int x = (a & 0x3f0) - drawX, y = ((a >> 16) & 0x1ff) - drawY;
  int w = ((b & 0x3ff) + 15) & ~15, h = (b >> 16) & 0x1ff;
  nano_gl_rect(0, x, y, x + w, y + h, c0, 0, 0);
  return 1;
 }
 if (cmd >= 0x20 && cmd < 0x40) {
  int gouraud = cmd & 0x10, quad = cmd & 0x08, textured = cmd & 0x04, n = quad ? 4 : 3, idx = 1;
  uint32_t clut = 0, tpage = lGPUstatusRet & 0x1ff;
  int x[4], y[4], u[4] = {0}, v[4] = {0};
  uint32_t col[4];
  for (int i = 0; i < n; ++i) {
   col[i] = gouraud && i ? GETLE32(&list[idx++]) & 0xffffff : c0;
   uint32_t xy = GETLE32(&list[idx++]);
   x[i] = nano_gl_coord(xy, 0, ox);
   y[i] = nano_gl_coord(xy, 16, oy);
   if (textured) {
    uint32_t uv = GETLE32(&list[idx++]);
    u[i] = uv & 255; v[i] = uv >> 8 & 255;
    if (i == 0) clut = uv >> 16;
    if (i == 1) tpage = uv >> 16 & 0x1ff;
   }
  }
  if (textured) /* like the hardware, textured polygons set the current page */
   lGPUstatusRet = (lGPUstatusRet & ~0x1ff) | tpage;
  uint32_t key = nano_gl_key(textured, textured && (cmd & 1), cmd & 2, tpage, clut);
  int du = 0, dv = 0, umin = u[0], umax = u[0], vmin = v[0], vmax = v[0];
  for (int i = 1; i < n; ++i) {
   if (u[i] < umin) umin = u[i]; if (u[i] > umax) umax = u[i];
   if (v[i] < vmin) vmin = v[i]; if (v[i] > vmax) vmax = v[i];
  }
  unsigned block = textured ? nano_gl_block(umin, umax, vmin, vmax, &du, &dv) : 0;
  for (int i = 0; i < n; ++i) { u[i] -= du; v[i] -= dv; }
  if (nano_gl_cur_n + 6 > NANO_GL_MAX_VERTICES || !nano_gl_begin(key, block)) return 1;
  for (int i = 0; i < 3; ++i) nano_gl_put(key, x[i], y[i], col[i], u[i], v[i]);
  if (quad) {
   static const int second[3] = {1, 3, 2};
   for (int k = 0; k < 3; ++k) { int i = second[k]; nano_gl_put(key, x[i], y[i], col[i], u[i], v[i]); }
  }
  return 1;
 }
 if (cmd >= 0x40 && cmd < 0x60) return 1; /* lines are not drawn */
 if (cmd >= 0x60 && cmd < 0x80) {
  int textured = cmd & 4, idx = 2, u0 = 0, v0 = 0, w, h;
  uint32_t xy = GETLE32(&list[1]), clut = 0;
  if (textured) {
   uint32_t uv = GETLE32(&list[idx++]);
   u0 = uv & 255; v0 = uv >> 8 & 255; clut = uv >> 16;
  }
  switch (cmd & 0x18) {
   case 0x00: { uint32_t s = GETLE32(&list[idx]); w = s & 0x3ff; h = (s >> 16) & 0x1ff; break; }
   case 0x08: w = h = 1; break;
   case 0x10: w = h = 8; break;
   default: w = h = 16; break;
  }
  int x = nano_gl_coord(xy, 0, ox), y = nano_gl_coord(xy, 16, oy);
  uint32_t key = nano_gl_key(textured, textured && (cmd & 1), cmd & 2, lGPUstatusRet & 0x1ff, clut);
  nano_gl_rect(key, x, y, x + w, y + h, c0, u0, v0);
  return 1;
 }
 return 0;
}

/* When a frame drew nothing (videos, still pictures), show the VRAM display
   area itself as 15-bit textured quads. */
static void nano_gl_show_vram(int sx, int sy, int sw, int sh) {
 for (int y = 0; y < sh; y += 112)
  for (int x = sx; x < sx + sw;) {
   int page = (x & 1023) / 64, u0 = (x & 1023) - page * 64, cw = 112 - (u0 & 15);
   if (cw > sx + sw - x) cw = sx + sw - x;
   int ch = sh - y < 112 ? sh - y : 112, v = (sy + y) & 511;
   uint32_t tpage = page | (v >> 8) << 4 | 2 << 7;
   nano_gl_rect(nano_gl_key(1, 1, 0, tpage, 0), x - sx, y, x - sx + cw, y + ch, 0, u0, v & 255);
   x += cw;
  }
}

/* Called when the PS1 shows a new picture: copy this frame's primitives that
   touch the display area into the shown half, then capture the next frame. */
void nano_gl_flip(void) {
 if (!nano_gl_cur) nano_gl_setup();
 int sx = gpu.screen.src_x, sy = gpu.screen.src_y, sw = gpu.screen.hres, sh = gpu.screen.vres;
 if (sw <= 0) sw = 320;
 if (sh <= 0) sh = 240;
 /* A frame is complete when the game shows another buffer. Games that draw
    over several vsyncs keep accumulating; single-buffered ones publish
    after a few flips without a swap. */
 static int last_x = -1, last_y = -1, waits;
 if (nano_gl_cur_n && sx == last_x && sy == last_y && ++waits < 3 &&
     nano_gl_cur_n + 64 < NANO_GL_MAX_VERTICES && nano_gl_cur_b + 8 < NANO_GL_MAX_BATCHES)
  return;
 waits = 0; last_x = sx; last_y = sy;
 if (!nano_gl_cur_n) {
  /* Games at 30 fps flip twice per frame: keep the last frame unless the
     display area was uploaded to (videos, still pictures). */
  static uint32_t shown;
  uint32_t v = 0;
  for (int x = sx; x < sx + sw; x += 64) v = v * 31 + nano_gl_page_gen[((sy & 511) >> 8) * 16 + ((x & 1023) >> 6)];
  if (v == shown && nano_gl_frame.serial) return;
  shown = v;
  nano_gl_show_vram(sx, sy, sw, sh);
 }
 sx = sy = 0; /* captured coordinates are relative to the drawing area */
 nano_gl_batch_t *ob = nano_gl_batch_table(1);
 nano_gl_vertex_t *ov = (nano_gl_vertex_t *)((char *)nano_gl_buffer() + NANO_GL_HALF);
 int n = 0, nb = 0;
 for (int b = 0; b < nano_gl_cur_b; ++b) {
  const nano_gl_batch_t *in = &nano_gl_cur_batches[b];
  int first = n;
  for (int i = in->first; i + 3 <= in->first + in->count; i += 3) {
   const nano_gl_vertex_t *t = nano_gl_cur + i;
   int x0 = t[0].x, x1 = t[0].x, y0 = t[0].y, y1 = t[0].y;
   for (int k = 1; k < 3; ++k) {
    if (t[k].x < x0) x0 = t[k].x; if (t[k].x > x1) x1 = t[k].x;
    if (t[k].y < y0) y0 = t[k].y; if (t[k].y > y1) y1 = t[k].y;
   }
   if (x1 < sx || y1 < sy || x0 >= sx + sw || y0 >= sy + sh) continue;
   memcpy(ov + n, t, 3 * sizeof(*t));
   for (int k = 0; k < 3; ++k, ++n) { ov[n].x += ARCADE_GL_ORIGIN; ov[n].y += ARCADE_GL_ORIGIN; }
  }
  if (n == first) continue;
  if (nb && ob[nb - 1].key == in->key && ob[nb - 1].version == in->version) ob[nb - 1].count += n - first;
  else ob[nb++] = (nano_gl_batch_t){in->key, in->version, first, n - first};
 }
 nano_gl_frame.vertices = ov;
 nano_gl_frame.batches = ob;
 nano_gl_frame.batch_count = nb;
 nano_gl_frame.count = n;
 nano_gl_frame.x = sx; nano_gl_frame.y = sy; nano_gl_frame.w = sw; nano_gl_frame.h = sh;
 ++nano_gl_frame.serial;
 nano_gl_cur_n = nano_gl_cur_b = 0;
}

/* RGBA8888 bytes (GL_RGBA, GL_UNSIGNED_BYTE: the format proven on the
   device); colour 0 is transparent. */
static inline uint32_t nano_gl_rgba(uint16_t p) {
 if (!p) return 0;
 uint32_t r = p & 31, g = p >> 5 & 31, b = p >> 10 & 31;
 return 0xff000000u | (b << 3 | b >> 2) << 16 | (g << 3 | g >> 2) << 8 | (r << 3 | r >> 2);
}
/* RGBA8888 texels for a batch's block, in the 128 KiB scratch buffer. */
const uint32_t *nano_gl_texels(uint32_t key, uint32_t version, int *size) {
 uint32_t *out = nano_gl_scratch(), lut[256];
 const uint16_t *vram = gpu.vram;
 unsigned block = version >> 22;
 int s = 256 >> (block >> 8), bu = (block >> 4 & 15) * 16, bv = (block & 15) * 16;
 int px = (key & 15) * 64, py = (key >> 4 & 1) * 256, depth = key >> 5 & 3;
 int cx = (key >> 7 & 63) * 16, cy = key >> 13 & 511;
 if (depth < 2) {
  const uint16_t *clut = vram + cy * 1024;
  for (int i = 0; i < (depth ? 256 : 16); ++i) lut[i] = nano_gl_rgba(clut[(cx + i) & 1023]);
 }
 for (int row = 0; row < s; ++row) {
  const uint16_t *src = vram + ((py + bv + row) & 511) * 1024;
  if (depth == 0)
   for (int j = bu / 4; j < (bu + s) / 4; ++j, out += 4) {
    unsigned h = src[(px + j) & 1023];
    out[0] = lut[h & 15]; out[1] = lut[h >> 4 & 15]; out[2] = lut[h >> 8 & 15]; out[3] = lut[h >> 12];
   }
  else if (depth == 1)
   for (int j = bu / 2; j < (bu + s) / 2; ++j, out += 2) {
    unsigned h = src[(px + j) & 1023];
    out[0] = lut[h & 255]; out[1] = lut[h >> 8];
   }
  else
   for (int j = bu; j < bu + s; ++j) *out++ = nano_gl_rgba(src[(px + j) & 1023]);
 }
 *size = s;
 ++nano_gl_frame.uploads;
 nano_gl_frame.upload_bytes += s * s * 4;
 return nano_gl_scratch();
}
