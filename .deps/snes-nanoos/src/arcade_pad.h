/* Touch controls ported from the Arcade app (experiments/nano-arcade controller.inc,
 * picodrive/display.c, nano-controls.h, nano-touch.h) for the NanoOS game builds.
 * Landscape 432x240, framebuffer fb[x * 240 + 239 - y]. Same positions, sizes,
 * translucent fills, arrows, PlayStation symbols and touch scoring as Arcade.
 * SNES port copy: adds X and Y glyphs and ap_layout_snes. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { AP_W = 432, AP_H = 240, AP_MARGIN = 5, AP_SYS_Y = 18, AP_SYS_GAP = 32, AP_SYS_RY = 9 };
enum { AP_MISS = 0x7fffffff, AP_PADDING = 1 << 20 };
#define AP_FILL 0xd34a4e56u
#define AP_PRESSED 0xf04a7976u
#define AP_WHITE 0xfffaf8e9u
#define AP_AQUA 0xff66e7d2u

enum { AP_ROUND, AP_SYSTEM, AP_PS_SYMBOL };
typedef struct { unsigned key; int x, y, rx, ry; const char *label; uint8_t kind; uint8_t margin; } ap_button;
typedef struct {
    int pad_x, pad_y, pad_r;
    uint8_t chevrons;                      /* 0: PlayStation/GBA arrows, 1: Genesis chevrons */
    unsigned up, down, left, right;
    ap_button b[12];
    unsigned n;
} ap_layout;

/* ---- touch scoring (nano-touch.h) ---- */
static inline int ap_padded_score(int dx, int dy, int rx, int ry, bool rect, int margin) {
    int x = abs(dx), y = abs(dy);
    if (x > rx + margin || y > ry + margin) return AP_MISS;
    bool visible = x <= rx && y <= ry;
    if (!rect) {
        int arc_x = x > rx - ry ? x - (rx - ry) : 0, r2 = arc_x * arc_x + y * y;
        if (r2 > (ry + margin) * (ry + margin)) return AP_MISS;
        visible = r2 <= ry * ry;
    }
    return (visible ? 0 : AP_PADDING) + x * x + y * y;
}
static inline int ap_system_score(int dx, int dy, int rx, int ry) {
    int x = abs(dx), y = abs(dy);
    if (x > rx + 8 || y > 2 * ry) return AP_MISS;
    return (x <= rx && y <= ry ? 0 : AP_PADDING) + x * x + y * y;
}
static inline unsigned ap_input(const ap_layout *L, int x, int y) {
    int dx = x - L->pad_x, dy = y - L->pad_y;
    int best = ap_padded_score(dx, dy, L->pad_r, L->pad_r, false, 20);
    unsigned key = 0;
    for (unsigned i = 0; i < L->n; ++i) {
        const ap_button *b = &L->b[i];
        int s = b->kind == AP_SYSTEM && !b->margin ? ap_system_score(x - b->x, y - b->y, b->rx, b->ry)
              : ap_padded_score(x - b->x, y - b->y, b->rx, b->ry, b->kind == AP_SYSTEM, b->margin ? b->margin : 20);
        if (s < best) { best = s; key = b->key; }
    }
    if (key || best == AP_MISS) return key;
    int t = L->chevrons ? 7 : 6, ax = abs(dx), ay = abs(dy);
    unsigned m = 0;
    if (ax >= t && 2 * ax >= ay) m |= dx < 0 ? L->left : L->right;
    if (ay >= t && 2 * ay >= ax) m |= dy < 0 ? L->up : L->down;
    return m;
}

/* ---- drawing ---- */
/* Black out everything outside the game picture, so the translucent controls blend
 * over a clean background each frame instead of piling up on the last one. */
static inline void ap_clear_outside(uint32_t *fb, int ox, int oy, int w, int h) {
    for (int x = 0; x < AP_W; ++x) {
        uint32_t *col = fb + x * AP_H;
        if (x < ox || x >= ox + w) { for (int y = 0; y < AP_H; ++y) col[y] = 0xff000000u; continue; }
        for (int y = 0; y < oy; ++y) col[AP_H - 1 - y] = 0xff000000u;
        for (int y = oy + h; y < AP_H; ++y) col[AP_H - 1 - y] = 0xff000000u;
    }
}
static inline uint32_t ap_blend(uint32_t base, uint32_t c) {
    unsigned a = c >> 24;
    if (a == 255) return c;
    unsigned rb = (((base & 0xff00ff) * (256 - a)) + ((c & 0xff00ff) * a)) >> 8;
    unsigned g = (((base & 0xff00) * (256 - a)) + ((c & 0xff00) * a)) >> 8;
    return 0xff000000u | (rb & 0xff00ff) | (g & 0xff00);
}
/* Optional: where the pixel under (x, y) can be read from cached memory. The frame
 * buffer may be uncached, and reading it back for every translucent dot is slow. */
static uint32_t (*ap_base_fn)(int x, int y);
static inline void ap_dot(uint32_t *fb, int x, int y, uint32_t c) {
    if ((unsigned)x >= AP_W || (unsigned)y >= AP_H) return;
    uint32_t *p = fb + x * AP_H + (AP_H - 1 - y);
    if ((c >> 24) == 255u) { *p = c; return; }
    *p = ap_blend(ap_base_fn ? ap_base_fn(x, y) : *p, c);
}
static inline bool ap_inside(int dx, int dy, int rx, int ry) {
    if (abs(dx) > rx || abs(dy) > ry) return false;
    if (rx != ry) { int e = abs(dx) - (rx - ry); dx = e > 0 ? e : 0; }
    return dx * dx + dy * dy <= ry * ry;
}
static inline void ap_shape(uint32_t *fb, int cx, int cy, int rx, int ry, uint32_t c, bool rect) {
    /* x outer, y inner: a screen column is contiguous in fb, so this walks memory in order */
    for (int x = -rx; x <= rx; ++x)
        for (int y = ry; y >= -ry; --y)
            if (rect || ap_inside(x, y, rx, ry)) ap_dot(fb, cx + x, cy + y, c);
}
/* 5x7 capitals and digits (nano_system_letter plus B, D, N, P, T, 1, 2) */
static inline const uint8_t *ap_letter(char c) {
    static const uint8_t g[][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {16,16,16,16,16,16,31}, {30,17,17,30,20,18,17}, {15,16,16,14,1,1,30},
        {31,4,4,4,4,4,4}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31}, {17,17,17,17,10,10,4},
        {14,4,4,4,4,4,14}, {17,25,21,19,17,17,17}, {30,17,17,30,16,16,16}, {14,17,17,17,17,17,14},
        {31,16,16,30,16,16,16}, {17,18,20,24,20,18,17},
        {14,17,19,21,25,17,14}, {31,2,4,2,1,17,14}, {2,6,10,18,31,2,2}, {31,16,30,1,1,17,14},
        {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14}, {14,17,17,15,1,2,12},
        {17,17,17,31,17,17,17}, {17,27,21,21,17,17,17}, {31,1,2,4,8,16,31},
        {17,17,10,4,10,17,17}, {17,17,10,4,4,4,4}, {0,0,0,0,0,0,0},
    };
    const char *k = "ABCDELRST12VINPOFK03456789HMZXY ";
    const char *p = strchr(k, c);
    return g[p && c ? p - k : 8];
}
static inline void ap_text(uint32_t *fb, int cx, int cy, const char *s, uint32_t c, int scale) {
    int n = (int)strlen(s), x0 = cx - (n * 6 - 1) * scale / 2, y0 = cy - 7 * scale / 2;
    for (; *s; ++s, x0 += 6 * scale) {
        const uint8_t *r = ap_letter(*s);
        for (int y = 0; y < 7 * scale; ++y)
            for (int x = 0; x < 5 * scale; ++x)
                if (r[y / scale] & (16u >> (x / scale))) ap_dot(fb, x0 + x, y0 + y, c);
    }
}
static const struct { int dx, dy; uint32_t color; uint16_t rows[9]; } ap_ps_faces[4] = {
    {0, -1, 0xff80e6ba, {0x010, 0x028, 0x028, 0x044, 0x044, 0x082, 0x082, 0x101, 0x1ff}},  /* triangle */
    {1, 0, 0xffff908a, {0x038, 0x0c6, 0x082, 0x101, 0x101, 0x101, 0x082, 0x0c6, 0x038}},   /* circle */
    {0, 1, 0xff8dc6ff, {0x101, 0x082, 0x044, 0x028, 0x010, 0x028, 0x044, 0x082, 0x101}},   /* cross */
    {-1, 0, 0xffffa9d7, {0x1ff, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x101, 0x1ff}},  /* square */
};
static inline void ap_draw(uint32_t *fb, const ap_layout *L, unsigned keys) {
    ap_shape(fb, L->pad_x, L->pad_y, L->pad_r, L->pad_r, AP_FILL, false);
    const unsigned dir[4] = {L->up, L->right, L->down, L->left};
    for (int i = 0; i < 4; ++i) {
        uint32_t ink = keys & dir[i] ? AP_AQUA : AP_WHITE;
        int rows = L->chevrons ? L->pad_r * 10 / 45 : L->pad_r * 8 / 38;
        int off = L->chevrons ? L->pad_r * 32 / 45 : L->pad_r * 28 / 38, hollow = rows * 4 / 10;
        for (int d = 0; d < rows; ++d)
            for (int a = -d; a <= d; ++a) {
                if (L->chevrons && d > hollow && abs(a) < d - hollow) continue;
                int dx = a, dy = d - off;
                for (int j = 0; j < i; ++j) { int t = dx; dx = -dy; dy = t; }
                ap_dot(fb, L->pad_x + dx, L->pad_y + dy, ink);
            }
    }
    for (unsigned i = 0; i < L->n; ++i) {
        const ap_button *b = &L->b[i];
        ap_shape(fb, b->x, b->y, b->rx, b->ry, keys & b->key ? AP_PRESSED : AP_FILL, b->kind == AP_SYSTEM);
        if (b->kind == AP_PS_SYMBOL) {
            for (unsigned f = 0; f < 4; ++f) {
                if (!b->label || b->label[0] != "TCXS"[f]) continue;
                int sc = b->rx >= 24 ? 3 : 2, half = 9 * sc / 2;
                for (int x = 0; x < 9 * sc; ++x)
                    for (int y = 9 * sc - 1; y >= 0; --y)
                        if (ap_ps_faces[f].rows[y / sc] & (0x100u >> (x / sc))) ap_dot(fb, b->x + x - half, b->y + y - half, ap_ps_faces[f].color);
            }
        } else if (b->label) {
            ap_text(fb, b->x, b->y, b->label, AP_WHITE, b->kind == AP_ROUND && b->label[1] == 0 && b->rx >= 18 ? (b->rx >= 26 ? 3 : 2) : 1);
        }
    }
}
static inline void ap_add(ap_layout *L, unsigned key, int x, int y, int rx, int ry, const char *label, uint8_t kind, uint8_t margin) {
    if (L->n < 12) L->b[L->n++] = (ap_button){key, x, y, rx, ry, label, kind, margin};
}
static inline void ap_system(ap_layout *L, unsigned select, unsigned start) {
    if (select) ap_add(L, select, AP_W / 2 - AP_SYS_GAP, AP_SYS_Y, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 0);
    ap_add(L, start, select ? AP_W / 2 + AP_SYS_GAP : AP_W / 2, AP_SYS_Y, 24, AP_SYS_RY, "START", AP_SYSTEM, 0);
}
/* PlayStation: Arcade's ps_layout (wide). */
static inline void ap_layout_ps1(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                 unsigned tri, unsigned cir, unsigned crs, unsigned sqr,
                                 unsigned l1, unsigned r1, unsigned l2, unsigned r2, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 48; L->pad_y = AP_H - 1 - AP_MARGIN - 48; L->pad_r = 48;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int fx = AP_W - 1 - AP_MARGIN - 68, fy = AP_H - 1 - AP_MARGIN - 68;
    const unsigned k[4] = {tri, cir, crs, sqr};
    for (int i = 0; i < 4; ++i)
        ap_add(L, k[i], fx + 41 * ap_ps_faces[i].dx, fy + 41 * ap_ps_faces[i].dy, 27, 27, &"T\0C\0X\0S"[i * 2], AP_PS_SYMBOL, 0);
    int sy = AP_H / 12, iy = sy + 34;
    ap_add(L, l2, 26, sy, 22, 13, "L2", AP_ROUND, 0);
    ap_add(L, r2, AP_W - 26, sy, 22, 13, "R2", AP_ROUND, 0);
    ap_add(L, l1, 26, iy, 22, 13, "L1", AP_ROUND, 0);
    ap_add(L, r1, AP_W - 26, iy, 22, 13, "R1", AP_ROUND, 0);
    ap_system(L, select, start);
}
/* Game Boy Advance: Arcade's layout with shoulders; A/B and system keys get the wider Advance halo. */
static inline void ap_layout_gba(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                 unsigned a, unsigned b, unsigned l, unsigned r, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 48; L->pad_y = AP_H - 1 - AP_MARGIN - 48; L->pad_r = 48;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int ax = AP_W - 1 - AP_MARGIN - 28, by = AP_H - 1 - AP_MARGIN - 27;
    ap_add(L, b, ax - 55, by, 27, 27, "B", AP_ROUND, 42);
    ap_add(L, a, ax, by - 33, 28, 28, "A", AP_ROUND, 42);
    ap_add(L, l, 18, 20, 15, 12, "L", AP_ROUND, 0);
    ap_add(L, r, AP_W - 19, 20, 15, 12, "R", AP_ROUND, 0);
    ap_add(L, select, AP_W / 2 - AP_SYS_GAP, AP_SYS_Y, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 34);
    ap_add(L, start, AP_W / 2 + AP_SYS_GAP, AP_SYS_Y, 24, AP_SYS_RY, "START", AP_SYSTEM, 34);
}
/* Genesis: Arcade's PicoDrive layout (wide): chevron pad, A B C rising to the right, START. */
static inline void ap_layout_md(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                unsigned a, unsigned b, unsigned c, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 56; L->pad_y = AP_H - 1 - AP_MARGIN - 56; L->pad_r = 56; L->chevrons = 1;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int r = 28, cx = AP_W - 1 - AP_MARGIN - r, ay = AP_H - 1 - AP_MARGIN - r;
    ap_add(L, a, cx - 80, ay, r, r, "A", AP_ROUND, 42);
    ap_add(L, b, cx - 40, ay - 45, r, r, "B", AP_ROUND, 42);
    ap_add(L, c, cx, ay - 90, r, r, "C", AP_ROUND, 42);
    ap_add(L, start, AP_W / 2, AP_SYS_Y, 24, AP_SYS_RY, "START", AP_SYSTEM, 34);
}

/* Super Nintendo: arrow pad, X A B Y diamond on the right, L R shoulders, SELECT START. */
static inline void ap_layout_snes(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                  unsigned a, unsigned b, unsigned x, unsigned y,
                                  unsigned l, unsigned r, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 50; L->pad_y = AP_H - 1 - AP_MARGIN - 50; L->pad_r = 50;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int rr = 22, d = 38, fx = AP_W - 1 - AP_MARGIN - d - rr, fy = AP_H - 1 - AP_MARGIN - d - rr;
    ap_add(L, x, fx, fy - d, rr, rr, "X", AP_ROUND, 16);
    ap_add(L, a, fx + d, fy, rr, rr, "A", AP_ROUND, 16);
    ap_add(L, b, fx, fy + d, rr, rr, "B", AP_ROUND, 16);
    ap_add(L, y, fx - d, fy, rr, rr, "Y", AP_ROUND, 16);
    ap_add(L, l, 26, 20, 22, 13, "L", AP_ROUND, 0);
    ap_add(L, r, AP_W - 26, 20, 22, 13, "R", AP_ROUND, 0);
    ap_system(L, select, start);
}

/* Small FPS and CPU MHz readout on the left edge, between the shoulder buttons and
 * the d-pad (clear of every control on all three layouts). FPS is green at full
 * speed, amber from 75%, red below. MHz is read back from CLKCON 0x3c500000. */
static inline unsigned ap_cpu_mhz(void) {
    static unsigned mhz;
    if (mhz) return mhz;
    volatile uint32_t *clk = (volatile uint32_t *)0x3c500000u;
    uint32_t parent = clk[0], src = parent >> 12 & 3, khz = 24000;
    if (src) {
        uint32_t v = clk[(0x1c + 4 * src) / 4], p = v >> 23 & 63, m = v >> 3 & 1023, sh = v & 7;
        khz = p && p <= 24 && !(v & 0x007fe000u) ? (24000u * m / p) >> sh : 0;
    }
    uint32_t c = clk[1], div = ((parent & 15) + 1) * ((c & 0x40000000u) && !(c & 0x81818181u) ? 2 * ((c >> 25 & 31) + 1) : 1);
    mhz = khz >= 24000 && khz <= 1200000 ? (khz / div + 500) / 1000 : 1;   /* 1 = unreadable */
    return mhz;
}
static inline void ap_hud(uint32_t *fb, unsigned fps, unsigned speed) {
    char a[12], b[12];
    unsigned m = ap_cpu_mhz(), i = 0, j = 0;
    char t[8]; int n = 0;
    do t[n++] = (char)('0' + fps % 10), fps /= 10; while (fps && n < 4);
    while (n) a[i++] = t[--n];
    a[i++] = 'F'; a[i++] = 'P'; a[i++] = 'S'; a[i] = 0;
    if (m > 1) { do t[n++] = (char)('0' + m % 10), m /= 10; while (m && n < 4); while (n) b[j++] = t[--n]; }
    else b[j++] = '0';
    b[j++] = 'M'; b[j++] = 'H'; b[j++] = 'Z'; b[j] = 0;
    for (int x = 0; x < 36; ++x) for (int y = 76; y < 98; ++y) fb[x * AP_H + AP_H - 1 - y] = 0xff000000u;
    uint32_t c = speed >= 98 ? 0xff5ee07au : speed >= 75 ? 0xffffc04du : 0xffff6b6bu;
    ap_text(fb, 1 + (int)(i * 6 - 1) / 2, 80, a, c, 1);
    ap_text(fb, 1 + (int)(j * 6 - 1) / 2, 92, b, AP_WHITE, 1);
}
