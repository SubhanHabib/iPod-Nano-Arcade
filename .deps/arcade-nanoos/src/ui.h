/* Arcade drawing: the 240x432 portrait panel (lcd_back() is row-major, 240 wide), a clip
 * rectangle, anti-aliased rounded corners, 4-bit fonts and the pre-rendered art (art.h). */
#pragma once
#include <stdint.h>
#include "art.h"

#define UW 240
#define UH 432

static uint32_t *fb;
static int cx0, cy0 = 0, cx1 = UW, cy1 = UH;   /* clip [cx0, cx1) x [cy0, cy1) */
static void clip(int x0, int y0, int x1, int y1) {
    cx0 = x0 < 0 ? 0 : x0; cy0 = y0 < 0 ? 0 : y0; cx1 = x1 > UW ? UW : x1; cy1 = y1 > UH ? UH : y1;
}
static void noclip(void) { cx0 = 0; cy0 = 0; cx1 = UW; cy1 = UH; }

static inline uint32_t mix(uint32_t a, uint32_t b, unsigned t) {   /* t/255 of a over b */
    uint32_t rb = ((a & 0xff00ffu) * t + (b & 0xff00ffu) * (255 - t)) >> 8 & 0xff00ffu;
    uint32_t g = ((a & 0x00ff00u) * t + (b & 0x00ff00u) * (255 - t)) >> 8 & 0x00ff00u;
    return rb | g;
}
static inline void put(int x, int y, uint32_t c, unsigned a) {
    if (x < cx0 || x >= cx1 || y < cy0 || y >= cy1 || !a) return;
    uint32_t *p = fb + y * UW + x;
    *p = 0xff000000u | (a >= 255 ? c : mix(c, *p, a));
}
static void fill(int x0, int y0, int x1, int y1, uint32_t c) {
    if (x0 < cx0) x0 = cx0; if (y0 < cy0) y0 = cy0; if (x1 > cx1) x1 = cx1; if (y1 > cy1) y1 = cy1;
    c |= 0xff000000u;
    for (int y = y0; y < y1; ++y) { uint32_t *p = fb + y * UW; for (int x = x0; x < x1; ++x) p[x] = c; }
}
/* coverage (0..255) of pixel (x, y) by the corner circle centred (cx, cy) in 1/16 px, radius r */
static unsigned corner_cov(int x, int y, int ccx, int ccy, int r) {
    int dx = x * 16 + 8 - ccx, dy = y * 16 + 8 - ccy, R = r * 16;
    int d2 = dx * dx + dy * dy, lo = (R - 8) * (R - 8), hi = (R + 8) * (R + 8);
    if (R < 8) lo = 0;
    if (d2 <= lo) return 255;
    if (d2 >= hi) return 0;
    return (unsigned)((hi - d2) * 255 / (hi - lo));
}
/* the coverage of pixel (x, y) in the rounded rectangle [x0, x1) x [y0, y1), radius r */
static unsigned rr_cov(int x, int y, int x0, int y0, int x1, int y1, int r) {
    int ccx, ccy;
    if (x < x0 + r) ccx = (x0 + r) * 16; else if (x >= x1 - r) ccx = (x1 - r) * 16; else return 255;
    if (y < y0 + r) ccy = (y0 + r) * 16; else if (y >= y1 - r) ccy = (y1 - r) * 16; else return 255;
    return corner_cov(x, y, ccx, ccy, r);
}
static void rrect(int x0, int y0, int x1, int y1, int r, uint32_t c) {
    if (2 * r > x1 - x0) r = (x1 - x0) / 2;
    if (2 * r > y1 - y0) r = (y1 - y0) / 2;
    fill(x0, y0 + r, x1, y1 - r, c);
    fill(x0 + r, y0, x1 - r, y0 + r, c);
    fill(x0 + r, y1 - r, x1 - r, y1, c);
    for (int y = y0; y < y0 + r; ++y) for (int x = x0; x < x0 + r; ++x) {
        put(x, y, c, rr_cov(x, y, x0, y0, x1, y1, r));
        put(x1 - 1 - (x - x0), y, c, rr_cov(x1 - 1 - (x - x0), y, x0, y0, x1, y1, r));
        put(x, y1 - 1 - (y - y0), c, rr_cov(x, y1 - 1 - (y - y0), x0, y0, x1, y1, r));
        put(x1 - 1 - (x - x0), y1 - 1 - (y - y0), c, rr_cov(x1 - 1 - (x - x0), y1 - 1 - (y - y0), x0, y0, x1, y1, r));
    }
}
/* paint `bg` outside the rounded corners of [x0, x1) x [y0, y1) (after drawing a square card) */
static void rcut(int x0, int y0, int x1, int y1, int r, uint32_t bg) {
    for (int y = 0; y < r; ++y) for (int x = 0; x < r; ++x) {
        int xs[2] = {x0 + x, x1 - 1 - x}, ys[2] = {y0 + y, y1 - 1 - y};
        for (int i = 0; i < 2; ++i) for (int j = 0; j < 2; ++j)
            put(xs[i], ys[j], bg, 255 - rr_cov(xs[i], ys[j], x0, y0, x1, y1, r));
    }
}
static void disc(int cx, int cy, int r, uint32_t c) { rrect(cx - r, cy - r, cx + r, cy + r, r, c); }

/* ---------- text ---------- */
static int text_w(const ar_font *f, const char *s, int sp) {
    int n = 0;
    for (; *s; ++s) { unsigned ch = (unsigned char)*s; if (ch < 127) n += f->g[ch].adv + sp; }
    return n ? n - sp : 0;
}
static int text(const ar_font *f, int x, int y, const char *s, uint32_t c, int sp) {
    for (; *s; ++s) {
        unsigned ch = (unsigned char)*s;
        if (ch >= 127) continue;
        const ar_glyph *g = &f->g[ch];
        if (x < cx1 && x + g->w > cx0 && y < cy1 && y + f->h > cy0)
            for (int j = 0; j < f->h; ++j)
                for (int i = 0; i < g->w; ++i) {
                    unsigned k = (unsigned)(j * g->w + i), v = f->px[g->off + (k >> 1)] >> ((k & 1) * 4) & 15;
                    if (v) put(x + i, y + j, c, v * 17);
                }
        x += g->adv + sp;
    }
    return x;
}
static void text_r(const ar_font *f, int xr, int y, const char *s, uint32_t c, int sp) { text(f, xr - text_w(f, s, sp), y, s, c, sp); }
static void text_c(const ar_font *f, int xc, int y, const char *s, uint32_t c, int sp) { text(f, xc - text_w(f, s, sp) / 2, y, s, c, sp); }
/* word-wrap s into at most `maxl` lines of width w; the last line ends in "…" (\x05) when cut.
 * Lines go to out[i] (each 64 chars); returns the line count */
static int wrapw(const ar_font *f, const char *s, const int *ws, int maxl, char out[][64], int *cut) {
    int n = 0;
    while (*s == ' ') ++s;
    while (*s && n < maxl) {
        int k = 0, brk = -1, w = ws[n];
        while (s[k] && k < 63) {
            char t[64]; memcpy(t, s, (size_t)k + 1); t[k + 1] = 0;
            if (text_w(f, t, 0) > w) break;
            if (s[k + 1] == ' ' || s[k + 1] == 0) brk = k + 1;
            ++k;
        }
        int take = !s[k] ? k : brk > 0 ? brk : (k ? k : 1);
        memcpy(out[n], s, (size_t)take); out[n][take] = 0;
        s += take; while (*s == ' ') ++s;
        ++n;
        if (*s && n == maxl) {   /* cut: shorten the last line until "..." fits */
            char *l = out[n - 1]; size_t m = strlen(l);
            for (;;) {
                char t[68]; memcpy(t, l, m); memcpy(t + m, "\x05", 2);   /* "…" */
                if (text_w(f, t, 0) <= w || !m) { memcpy(l, t, m + 2); break; }
                --m; while (m && l[m - 1] == ' ') --m;
            }
            if (cut) *cut = 1;
        }
    }
    return n;
}
static int wrap(const ar_font *f, const char *s, int w, int maxl, char out[][64]) {
    int ws[8]; for (int i = 0; i < 8; ++i) ws[i] = w;
    return wrapw(f, s, ws, maxl > 8 ? 8 : maxl, out, 0);
}

/* ---------- art ---------- */
static void icon(const ar_art *a, int x, int y, uint32_t c) {
    for (int j = 0; j < a->h; ++j) for (int i = 0; i < a->w; ++i) put(x + i, y + j, c, a->a[j * a->w + i]);
}
/* a console pad (full colour, premultiplied ARGB) over what is there */
static void sil(const ar_art *a, int x, int y) {
    for (int j = 0; j < a->h; ++j) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        for (int i = 0; i < a->w; ++i) {
            int xx = x + i;
            if (xx < cx0 || xx >= cx1) continue;
            uint32_t *p = fb + yy * UW + xx;
            uint32_t d = a->rgb[j * a->w + i];
            unsigned da = d >> 24;
            if (da) {   /* premultiplied over */
                uint32_t q = *p, r = 0xff000000u;
                for (int s = 0; s < 24; s += 8) {
                    unsigned v = (d >> s & 255) + (q >> s & 255) * (255 - da) / 255;
                    r |= (v > 255 ? 255u : v) << s;
                }
                *p = r;
            }
        }
    }
}
