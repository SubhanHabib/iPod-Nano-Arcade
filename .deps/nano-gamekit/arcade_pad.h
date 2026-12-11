/* Touch controls ported from the Arcade app (experiments/nano-arcade controller.inc,
 * picodrive/display.c, nano-controls.h, nano-touch.h) for the NanoOS game builds.
 * Shared game-kit copy (nano-gamekit): the PS1 version (column-order drawing,
 * cached-base blending) plus portrait support.
 *
 * Screen: the panel buffer is 240x432, one row of the physical portrait screen
 * after another. Landscape (Home on the right, the kernel's touch frame): logical
 * (x, y) of 432x240 is fb[x * 240 + 239 - y]. Portrait (Home at the bottom, the
 * iPod turned a quarter clockwise from landscape): logical (x, y) of 240x432 is
 * fb[y * 240 + x], so a portrait row is contiguous. Touches always arrive in the
 * landscape frame; ap_input turns them for a portrait layout. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { AP_W = 432, AP_H = 240, AP_MARGIN = 5, AP_SYS_Y = 18, AP_SYS_GAP = 32, AP_SYS_RY = 9, AP_SYS_ICON_RX = 13 };
enum { AP_PW = 240, AP_PH = 432 };   /* portrait logical size */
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
    uint8_t portrait;                      /* 1: coordinates are portrait 240x432 */
    unsigned up, down, left, right;
    ap_button b[12];
    unsigned n;
    int menu_x, menu_y;                    /* centre of the game-kit menu button (0, 0: none) */
    int hud_x, hud_y;                      /* top-left of the FPS stats box (AP_HUD_W x AP_HUD_H; Debug info adds a line) */
} ap_layout;
enum { AP_MENU_RX = 14, AP_MENU_RY = 11, AP_HUD_W = 36, AP_HUD_LINE = 9, AP_HUD_H = 3 * AP_HUD_LINE + 4, AP_HUD_HD = AP_HUD_H + AP_HUD_LINE };

/* the orientation ap_dot draws in, set by ap_draw / ap_use from the layout */
static uint8_t ap_portrait;
static inline void ap_use(const ap_layout *L) { ap_portrait = L->portrait; }
/* landscape touch (kernel frame) -> layout coordinates */
static inline void ap_touch_to_layout(const ap_layout *L, int *x, int *y) {
    if (L->portrait) { int lx = *x, ly = *y; *x = AP_PW - 1 - ly; *y = lx; }
}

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
/* x, y: a touch in the landscape (kernel) frame */
static inline unsigned ap_input(const ap_layout *L, int x, int y) {
    ap_touch_to_layout(L, &x, &y);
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
/* 1 when a landscape-frame touch is on the menu button (a little padding around it) */
static inline bool ap_on_menu(const ap_layout *L, int x, int y) {
    if (!L->menu_x && !L->menu_y) return false;
    ap_touch_to_layout(L, &x, &y);
    return abs(x - L->menu_x) <= AP_MENU_RX + 4 && abs(y - L->menu_y) <= AP_MENU_RY + 4;
}

/* ---- drawing ---- */
/* Black out everything outside the game picture (landscape rectangle), so the translucent
 * controls blend over a clean background each frame instead of piling up on the last one. */
static inline void ap_clear_outside(uint32_t *fb, int ox, int oy, int w, int h) {
    for (int x = 0; x < AP_W; ++x) {
        uint32_t *col = fb + x * AP_H;
        if (x < ox || x >= ox + w) { for (int y = 0; y < AP_H; ++y) col[y] = 0xff000000u; continue; }
        for (int y = 0; y < oy; ++y) col[AP_H - 1 - y] = 0xff000000u;
        for (int y = oy + h; y < AP_H; ++y) col[AP_H - 1 - y] = 0xff000000u;
    }
}
/* portrait: black rows [y0, y1) (contiguous in fb) */
static inline void ap_clear_rows(uint32_t *fb, int y0, int y1) {
    if (y0 < 0) y0 = 0;
    if (y1 > AP_PH) y1 = AP_PH;
    for (uint32_t *p = fb + y0 * AP_PW, *e = fb + y1 * AP_PW; p < e; p += 4) { p[0] = p[1] = p[2] = p[3] = 0xff000000u; }
}
static inline uint32_t ap_blend(uint32_t base, uint32_t c) {
    unsigned a = c >> 24;
    if (a == 255) return c;
    unsigned rb = (((base & 0xff00ff) * (256 - a)) + ((c & 0xff00ff) * a)) >> 8;
    unsigned g = (((base & 0xff00) * (256 - a)) + ((c & 0xff00) * a)) >> 8;
    return 0xff000000u | (rb & 0xff00ff) | (g & 0xff00);
}
/* Optional: where the pixel under (x, y) (layout coordinates) can be read from cached
 * memory. The frame buffer may be uncached, and reading it back for every translucent
 * dot is slow. ap_base_black: everything under the controls is black (portrait). */
static uint32_t (*ap_base_fn)(int x, int y);
static bool ap_base_black;
static inline void ap_put(uint32_t *fb, int x, int y, uint32_t c) {
    uint32_t *p;
    if (ap_portrait) {
        if ((unsigned)x >= AP_PW || (unsigned)y >= AP_PH) return;
        p = fb + y * AP_PW + x;
    } else {
        if ((unsigned)x >= AP_W || (unsigned)y >= AP_H) return;
        p = fb + x * AP_H + (AP_H - 1 - y);
    }
    if ((c >> 24) == 255u) { *p = c; return; }
    *p = ap_blend(ap_base_black ? 0xff000000u : ap_base_fn ? ap_base_fn(x, y) : *p, c);
}
/* ---- recorded drawing (landscape) ----
 * What ap_draw puts on screen depends only on the layout and the keys held, so gk_controls
 * records it once as runs (a landscape column is contiguous in fb) and replays them each
 * frame: the same pixels in the same order, without the shape maths. A run is c_on while
 * its key is held, else c_off (key 0: always c_off). */
typedef struct { uint32_t idx; uint16_t x, y, len, spare; unsigned key; uint32_t c_off, c_on; } ap_run;
static ap_run *ap_rec;              /* recording into this (ap_rec_cap runs), else drawing */
static unsigned ap_rec_n, ap_rec_cap;
static bool ap_rec_full;            /* a dot did not fit, or the layout is portrait */
static unsigned ap_keys_now;        /* the keys ap_draw is drawing */
static inline void ap_record(int x, int y, uint32_t c_off, uint32_t c_on, unsigned key) {
    if (ap_portrait) { ap_rec_full = true; return; }
    if ((unsigned)x >= AP_W || (unsigned)y >= AP_H) return;
    if (!key) c_on = c_off;
    uint32_t idx = (uint32_t)x * AP_H + (AP_H - 1 - y);
    if (ap_rec_n) {
        ap_run *r = &ap_rec[ap_rec_n - 1];
        if (r->idx + r->len == idx && r->x == x && r->y - r->len == y && r->key == key && r->c_off == c_off && r->c_on == c_on) { ++r->len; return; }
    }
    if (ap_rec_n == ap_rec_cap) { ap_rec_full = true; return; }
    ap_rec[ap_rec_n++] = (ap_run){idx, (uint16_t)x, (uint16_t)y, 1, 0, key, c_off, c_on};
}
static inline void ap_dot(uint32_t *fb, int x, int y, uint32_t c) {
    if (ap_rec) ap_record(x, y, c, c, 0); else ap_put(fb, x, y, c);
}
/* a dot that is c_on while key is held */
static inline void ap_dotk(uint32_t *fb, int x, int y, uint32_t c_off, uint32_t c_on, unsigned key) {
    if (ap_rec) ap_record(x, y, c_off, c_on, key); else ap_put(fb, x, y, ap_keys_now & key ? c_on : c_off);
}
/* Optional, with ap_base_fn: the base is black outside columns [ap_pic_x0, ap_pic_x1) */
static int ap_pic_x0, ap_pic_x1;
static inline void ap_replay(uint32_t *fb, const ap_run *r, const ap_run *end, unsigned keys) {
    for (; r < end; ++r) {
        uint32_t c = keys & r->key ? r->c_on : r->c_off, *p = fb + r->idx;
        unsigned n = r->len;
        if ((c >> 24) != 255u && ap_base_fn && ap_pic_x1 > ap_pic_x0 && (r->x < ap_pic_x0 || r->x >= ap_pic_x1)) c = ap_blend(0xff000000u, c);
        if ((c >> 24) == 255u) { for (unsigned i = 0; i < n; ++i) p[i] = c; continue; }
        if (ap_base_fn) {
            uint32_t (*base)(int, int) = ap_base_fn;
            int x = r->x, y = r->y;
            for (unsigned i = 0; i < n; ++i) p[i] = ap_blend(base(x, y - (int)i), c);
        } else {
            for (unsigned i = 0; i < n; ++i) p[i] = ap_blend(p[i], c);
        }
    }
}
static inline bool ap_inside(int dx, int dy, int rx, int ry) {
    if (abs(dx) > rx || abs(dy) > ry) return false;
    if (rx != ry) { int e = abs(dx) - (rx - ry); dx = e > 0 ? e : 0; }
    return dx * dx + dy * dy <= ry * ry;
}
/* a filled rounded shape, c_on while key is held */
static inline void ap_shape_k(uint32_t *fb, int cx, int cy, int rx, int ry, uint32_t c_off, uint32_t c_on, unsigned key, bool rect) {
    /* walk memory in order: a landscape column / a portrait row is contiguous in fb */
    if (ap_portrait) {
        for (int y = -ry; y <= ry; ++y)
            for (int x = -rx; x <= rx; ++x)
                if (rect || ap_inside(x, y, rx, ry)) ap_dotk(fb, cx + x, cy + y, c_off, c_on, key);
        return;
    }
    for (int x = -rx; x <= rx; ++x)
        for (int y = ry; y >= -ry; --y)
            if (rect || ap_inside(x, y, rx, ry)) ap_dotk(fb, cx + x, cy + y, c_off, c_on, key);
}
static inline void ap_shape(uint32_t *fb, int cx, int cy, int rx, int ry, uint32_t c, bool rect) {
    ap_shape_k(fb, cx, cy, rx, ry, c, c, 0, rect);
}
/* 5x7 capitals and digits (nano_system_letter plus B, D, N, P, T, 1, 2; X Y U G . % / from the SNES, SMS and N64 copies) */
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
        {17,17,10,4,10,17,17}, {17,17,10,4,4,4,4}, {17,17,17,17,17,17,14},            /* X Y U */
        {0,0,0,0,0,12,12}, {24,25,2,4,8,19,3}, {14,17,16,23,17,17,15}, {1,1,2,4,8,16,16},   /* . % G / */
        {0,0,0,0,0,0,0},
    };
    const char *k = "ABCDELRST12VINPOFK03456789HMZXYU.%G/ ";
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
/* the menu button: a small rounded key with three bars (a "hamburger") */
static inline void ap_menu_icon(uint32_t *fb, const ap_layout *L, bool pressed) {
    if (!L->menu_x && !L->menu_y) return;
    int cx = L->menu_x, cy = L->menu_y;
    ap_shape(fb, cx, cy, AP_MENU_RX, AP_MENU_RY, pressed ? AP_PRESSED : AP_FILL, false);
    for (int bar = -1; bar <= 1; ++bar)
        for (int y = 0; y < 2; ++y)
            for (int x = -7; x <= 7; ++x) ap_dot(fb, cx + x, cy + bar * 5 + y - 1, AP_WHITE);
}
static inline void ap_draw(uint32_t *fb, const ap_layout *L, unsigned keys) {
    ap_use(L);
    ap_keys_now = keys;
    ap_shape(fb, L->pad_x, L->pad_y, L->pad_r, L->pad_r, AP_FILL, false);
    const unsigned dir[4] = {L->up, L->right, L->down, L->left};
    for (int i = 0; i < 4; ++i) {
        int rows = L->chevrons ? L->pad_r * 10 / 45 : L->pad_r * 8 / 38;
        int off = L->chevrons ? L->pad_r * 32 / 45 : L->pad_r * 28 / 38, hollow = rows * 4 / 10;
        for (int d = 0; d < rows; ++d)
            for (int a = -d; a <= d; ++a) {
                if (L->chevrons && d > hollow && abs(a) < d - hollow) continue;
                int dx = a, dy = d - off;
                for (int j = 0; j < i; ++j) { int t = dx; dx = -dy; dy = t; }
                ap_dotk(fb, L->pad_x + dx, L->pad_y + dy, AP_WHITE, AP_AQUA, dir[i]);
            }
    }
    for (unsigned i = 0; i < L->n; ++i) {
        const ap_button *b = &L->b[i];
        /* SELECT and START: an icon on a narrow pill; the touch area stays the full rx */
        int icon = b->kind == AP_SYSTEM && b->label ? !strcmp(b->label, "START") ? 1 : !strcmp(b->label, "SELECT") ? 2 : 0 : 0;
        ap_shape_k(fb, b->x, b->y, icon ? AP_SYS_ICON_RX : b->rx, b->ry, AP_FILL, AP_PRESSED, b->key, b->kind == AP_SYSTEM);
        if (icon == 1) {   /* start: a play triangle, 9 tall */
            for (int x = 0; x < 8; ++x)
                for (int y = -4 + x / 2; y <= 4 - x / 2; ++y) ap_dot(fb, b->x - 3 + x, b->y + y, AP_WHITE);
        } else if (icon == 2) {   /* select: two overlapping rectangles, the back one outlined */
            for (int x = -5; x <= 1; ++x)
                for (int y = -4; y <= 1; ++y)
                    if ((x == -5 || x == 1 || y == -4 || y == 1) && !(x >= -3 && y >= -2)) ap_dot(fb, b->x + x, b->y + y, AP_WHITE);
            for (int x = -2; x <= 4; ++x)
                for (int y = -1; y <= 4; ++y) ap_dot(fb, b->x + x, b->y + y, AP_WHITE);
        } else if (b->kind == AP_PS_SYMBOL) {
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
/* landscape defaults: readout on the left edge, menu button on the right edge opposite it */
static inline void ap_landscape_extras(ap_layout *L) { L->hud_x = 0; L->hud_y = 76; L->menu_x = AP_W - 1 - 4 - AP_MENU_RX; L->menu_y = 86; }
/* portrait defaults: readout and menu button at the two ends of the Select/Start row */
static inline void ap_portrait_extras(ap_layout *L, int row_y) {
    L->portrait = 1; L->hud_x = 0; L->hud_y = row_y - AP_HUD_H / 2; L->menu_x = AP_PW - 1 - 4 - AP_MENU_RX; L->menu_y = row_y;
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
    ap_landscape_extras(L);
}
/* PlayStation portrait: picture 240x180 at the top; shoulders, Select/Start, then pad and faces. */
static inline void ap_layout_ps1_portrait(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                          unsigned tri, unsigned cir, unsigned crs, unsigned sqr,
                                          unsigned l1, unsigned r1, unsigned l2, unsigned r2, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = 54; L->pad_y = 348; L->pad_r = 48;
    L->up = up; L->down = down; L->left = left; L->right = right;
    const unsigned k[4] = {tri, cir, crs, sqr};
    for (int i = 0; i < 4; ++i)
        ap_add(L, k[i], 176 + 38 * ap_ps_faces[i].dx, 348 + 38 * ap_ps_faces[i].dy, 24, 24, &"T\0C\0X\0S"[i * 2], AP_PS_SYMBOL, 0);
    ap_add(L, l2, 26, 202, 22, 13, "L2", AP_ROUND, 0);
    ap_add(L, l1, 74, 202, 22, 13, "L1", AP_ROUND, 0);
    ap_add(L, r1, AP_PW - 1 - 74, 202, 22, 13, "R1", AP_ROUND, 0);
    ap_add(L, r2, AP_PW - 1 - 26, 202, 22, 13, "R2", AP_ROUND, 0);
    ap_add(L, select, AP_PW / 2 - AP_SYS_GAP, 236, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 0);
    ap_add(L, start, AP_PW / 2 + AP_SYS_GAP, 236, 24, AP_SYS_RY, "START", AP_SYSTEM, 0);
    ap_portrait_extras(L, 236);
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
    ap_landscape_extras(L);
}
/* Game Boy Advance portrait: picture 240x160 (1:1) at the top. */
static inline void ap_layout_gba_portrait(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                          unsigned a, unsigned b, unsigned l, unsigned r, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = 60; L->pad_y = 330; L->pad_r = 52;
    L->up = up; L->down = down; L->left = left; L->right = right;
    ap_add(L, b, 152, 352, 29, 29, "B", AP_ROUND, 42);
    ap_add(L, a, 205, 310, 30, 30, "A", AP_ROUND, 42);
    ap_add(L, l, 26, 184, 22, 13, "L", AP_ROUND, 0);
    ap_add(L, r, AP_PW - 1 - 26, 184, 22, 13, "R", AP_ROUND, 0);
    ap_add(L, select, AP_PW / 2 - AP_SYS_GAP, 218, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 20);
    ap_add(L, start, AP_PW / 2 + AP_SYS_GAP, 218, 24, AP_SYS_RY, "START", AP_SYSTEM, 20);
    ap_portrait_extras(L, 218);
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
    ap_landscape_extras(L);
    L->menu_y = AP_SYS_Y;   /* C sits on the right edge: the top-right corner is free */
}
/* Genesis portrait: picture 240 wide at the top (4:3, 168 or 180 lines). */
static inline void ap_layout_md_portrait(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                         unsigned a, unsigned b, unsigned c, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = 60; L->pad_y = 336; L->pad_r = 54; L->chevrons = 1;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int r = 25;
    ap_add(L, a, 142, 376, r, r, "A", AP_ROUND, 30);
    ap_add(L, b, 178, 330, r, r, "B", AP_ROUND, 30);
    ap_add(L, c, 213, 284, r, r, "C", AP_ROUND, 30);
    ap_add(L, start, AP_PW / 2, 218, 24, AP_SYS_RY, "START", AP_SYSTEM, 20);
    ap_portrait_extras(L, 218);
}

/* FPS stats box, 36 wide (the GBA picture starts at x 36), one line each:
 *   "100%"  game speed, green at full speed (98%+), amber from 75%, red below
 *   "G  60" game fps: frames the emulator ran per second
 *   "S  60" screen fps: frames presented per second
 *   "M 216" CPU MHz (read back from CLKCON 0x3c500000), only when the caller passes one (Debug info) */
#ifndef AP_NO_CLKCON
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
#else
static inline unsigned ap_cpu_mhz(void) { return 1; }
#endif
/* one line of the box: label on the left, number (and suffix) on the right */
static inline void ap_hud_line(uint32_t *fb, int hx, int cy, const char *label, unsigned v, const char *suffix, uint32_t c) {
    char t[12]; int n = 0, k = 0; char d[6];
    if (v > 999u) v = 999u;
    do d[k++] = (char)('0' + v % 10), v /= 10; while (v);
    while (k) t[n++] = d[--k];
    while (*suffix) t[n++] = *suffix++;
    t[n] = 0;
    int ln = (int)strlen(label);
    if (ln) ap_text(fb, hx + 2 + (ln * 6 - 1) / 2, cy, label, c, 1);
    ap_text(fb, hx + AP_HUD_W - 2 - (n * 6 - 1) + (n * 6 - 1) / 2, cy, t, c, 1);
}
/* the box at the layout's hud_x/hud_y (opaque black); mhz 0: no MHz line */
static inline void ap_hud3_at(uint32_t *fb, const ap_layout *L, unsigned speed, unsigned game_fps, unsigned screen_fps, unsigned mhz) {
    ap_use(L);
    int hx = L->hud_x, hy = L->hud_y, h = mhz ? AP_HUD_HD : AP_HUD_H;
    if (L->portrait) { for (int y = hy; y < hy + h; ++y) for (int x = hx; x < hx + AP_HUD_W; ++x) fb[y * AP_PW + x] = 0xff000000u; }
    else { for (int x = hx; x < hx + AP_HUD_W; ++x) for (int y = hy; y < hy + h; ++y) fb[x * AP_H + AP_H - 1 - y] = 0xff000000u; }
    uint32_t c = speed >= 98 ? 0xff5ee07au : speed >= 75 ? 0xffffc04du : 0xffff6b6bu;
    int cy = hy + 2 + 3;   /* centre of the first line's 7 rows */
    ap_hud_line(fb, hx, cy, "", speed, "%", c);
    ap_hud_line(fb, hx, cy + AP_HUD_LINE, "G", game_fps, "", AP_WHITE);
    ap_hud_line(fb, hx, cy + 2 * AP_HUD_LINE, "S", screen_fps, "", AP_WHITE);
    if (mhz) ap_hud_line(fb, hx, cy + 3 * AP_HUD_LINE, "M", mhz > 1 ? mhz : 0, "", AP_WHITE);
}
/* the old call (one fps for both): game fps = screen fps, no MHz */
static inline void ap_hud_at(uint32_t *fb, const ap_layout *L, unsigned fps, unsigned speed) {
    ap_hud3_at(fb, L, speed, fps, fps, 0);
}
/* the old call: landscape, left edge */
static inline void ap_hud(uint32_t *fb, unsigned fps, unsigned speed) {
    ap_layout L; memset(&L, 0, sizeof L); ap_landscape_extras(&L);
    ap_hud_at(fb, &L, fps, speed);
}

/* ---------- the 8-bit and 16-bit ports (layouts from their own arcade_pad.h copies) ---------- */
/* portrait helpers: Select/Start (or one system key) on row y, centred */
static inline void ap_portrait_system(ap_layout *L, unsigned select, unsigned start, const char *start_label, int y) {
    if (select) ap_add(L, select, AP_PW / 2 - AP_SYS_GAP, y, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 20);
    ap_add(L, start, select ? AP_PW / 2 + AP_SYS_GAP : AP_PW / 2, y, 24, AP_SYS_RY, start_label, AP_SYSTEM, 20);
    ap_portrait_extras(L, y);
}
/* two face buttons (GBA-style: lower-left one, higher-right one) and the pad, below row y */
static inline void ap_portrait_two(ap_layout *L, int pad_y, unsigned lo, const char *lo_l, unsigned hi, const char *hi_l) {
    L->pad_x = 60; L->pad_y = pad_y; L->pad_r = 52;
    ap_add(L, lo, 152, pad_y + 22, 29, 29, lo_l, AP_ROUND, 42);
    ap_add(L, hi, 205, pad_y - 20, 30, 30, hi_l, AP_ROUND, 42);
}
/* Game Boy / Game Boy Color: the Advance layout without shoulders (Arcade's Pocket layout):
   D-pad lower left, B and A rising to the lower right, SELECT and START at the top centre. */
static inline void ap_layout_gb(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                unsigned a, unsigned b, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 48; L->pad_y = AP_H - 1 - AP_MARGIN - 48; L->pad_r = 48;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int ax = AP_W - 1 - AP_MARGIN - 28, by = AP_H - 1 - AP_MARGIN - 27;
    ap_add(L, b, ax - 55, by, 27, 27, "B", AP_ROUND, 42);
    ap_add(L, a, ax, by - 33, 28, 28, "A", AP_ROUND, 42);
    ap_add(L, select, AP_W / 2 - AP_SYS_GAP, AP_SYS_Y, 27, AP_SYS_RY, "SELECT", AP_SYSTEM, 34);
    ap_add(L, start, AP_W / 2 + AP_SYS_GAP, AP_SYS_Y, 24, AP_SYS_RY, "START", AP_SYSTEM, 34);
    ap_landscape_extras(L);
}
/* NES: the same shape as the Game Boy one */
static inline void ap_layout_nes(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                 unsigned a, unsigned b, unsigned select, unsigned start) {
    ap_layout_gb(L, up, down, left, right, a, b, select, start);
}
/* portrait for Game Boy / NES: picture rows 0 .. pic_h - 1 (216 for Game Boy, 210 for NES) */
static inline void ap_layout_ab_portrait(ap_layout *L, int pic_h, unsigned up, unsigned down, unsigned left, unsigned right,
                                         unsigned a, unsigned b, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->up = up; L->down = down; L->left = left; L->right = right;
    int row = pic_h + 26;
    ap_portrait_system(L, select, start, "START", row);
    ap_portrait_two(L, (row + 20 + AP_PH) / 2 + 4, b, "B", a, "A");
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
    ap_landscape_extras(L);
}
/* Super Nintendo portrait: picture rows 0 .. pic_h - 1 (210 for 256x224); L R, SELECT START, pad and diamond */
static inline void ap_layout_snes_portrait(ap_layout *L, int pic_h, unsigned up, unsigned down, unsigned left, unsigned right,
                                           unsigned a, unsigned b, unsigned x, unsigned y,
                                           unsigned l, unsigned r, unsigned select, unsigned start) {
    memset(L, 0, sizeof *L);
    L->up = up; L->down = down; L->left = left; L->right = right;
    int sh = pic_h + 22, row = sh + 32;
    ap_add(L, l, 26, sh, 22, 13, "L", AP_ROUND, 0);
    ap_add(L, r, AP_PW - 1 - 26, sh, 22, 13, "R", AP_ROUND, 0);
    ap_portrait_system(L, select, start, "START", row);
    int cy = (row + 20 + AP_PH) / 2 + 4, fx = 176, d = 36, rr = 21;
    L->pad_x = 58; L->pad_y = cy; L->pad_r = 50;
    ap_add(L, x, fx, cy - d, rr, rr, "X", AP_ROUND, 14);
    ap_add(L, a, fx + d, cy, rr, rr, "A", AP_ROUND, 14);
    ap_add(L, b, fx, cy + d, rr, rr, "B", AP_ROUND, 14);
    ap_add(L, y, fx - d, cy, rr, rr, "Y", AP_ROUND, 14);
}
/* Master System / Game Gear: GBA-style arrow pad, buttons 1 (lower left) and 2 (higher right),
 * one system key on top: PAUSE (Master System) or START (Game Gear). */
static inline void ap_layout_sms(ap_layout *L, unsigned up, unsigned down, unsigned left, unsigned right,
                                 unsigned b1, unsigned b2, unsigned start, const char *start_label) {
    memset(L, 0, sizeof *L);
    L->pad_x = AP_MARGIN + 52; L->pad_y = AP_H - 1 - AP_MARGIN - 52; L->pad_r = 52;
    L->up = up; L->down = down; L->left = left; L->right = right;
    int ax = AP_W - 1 - AP_MARGIN - 29, by = AP_H - 1 - AP_MARGIN - 29;
    ap_add(L, b1, ax - 60, by, 29, 29, "1", AP_ROUND, 42);
    ap_add(L, b2, ax, by - 36, 29, 29, "2", AP_ROUND, 42);
    ap_add(L, start, AP_W / 2, AP_SYS_Y, 24, AP_SYS_RY, start_label, AP_SYSTEM, 34);
    ap_landscape_extras(L);
}
/* portrait: picture rows 0 .. pic_h - 1 (180 Master System, 216 Game Gear) */
static inline void ap_layout_sms_portrait(ap_layout *L, int pic_h, unsigned up, unsigned down, unsigned left, unsigned right,
                                          unsigned b1, unsigned b2, unsigned start, const char *start_label) {
    memset(L, 0, sizeof *L);
    L->up = up; L->down = down; L->left = left; L->right = right;
    int row = pic_h + 26;
    ap_portrait_system(L, 0, start, start_label, row);
    ap_portrait_two(L, (row + 20 + AP_PH) / 2 + 4, b1, "1", b2, "2");
}
