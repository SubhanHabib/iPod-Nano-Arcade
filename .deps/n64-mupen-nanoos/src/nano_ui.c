#include "nano_ui.h"
#include "ui_art.h"

static const struct nanoos_api *A;
static int sys;
#define W 432
#define H 240
#define NAV 44
#define ROW 48
#define BG 0xffffffu
#define BLUE 0x2f7bf5u

static inline void dot(uint32_t *fb, int x, int y, uint32_t c) {
    if ((unsigned)x < W && (unsigned)y < H) fb[x * H + (H - 1) - y] = 0xff000000u | c;
}
static void fill(uint32_t *fb, int x0, int y0, int x1, int y1, uint32_t c) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
    c |= 0xff000000u;
    for (int x = x0; x < x1; ++x) { uint32_t *p = fb + x * H + (H - 1) - (y1 - 1); for (int y = y0; y < y1; ++y) *p++ = c; }
}
static uint32_t mix(uint32_t fg, uint32_t bg, unsigned lv) {   /* lv 0..3 */
    uint32_t r = 0;
    for (int s = 0; s < 24; s += 8) {
        int f = (int)(fg >> s & 255), b = (int)(bg >> s & 255);
        r |= (uint32_t)(b + (f - b) * (int)lv / 3) << s;
    }
    return r;
}
static void art(uint32_t *fb, const uint8_t *px, int w, int h, int x, int y, uint32_t fg, uint32_t bg, int clip0, int clip1) {
    for (int j = 0; j < h; ++j) {
        if (y + j < clip0 || y + j >= clip1) continue;
        for (int i = 0; i < w; ++i) {
            int k = j * w + i, v = px[k >> 2] >> ((k & 3) * 2) & 3;
            if (v) dot(fb, x + i, y + j, mix(fg, bg, (unsigned)v));
        }
    }
}
static int text_w(const ui_font_t *f, const char *s) {
    int n = 0;
    for (; *s; ++s) if (*s >= 32 && *s < 127) n += f->g[*s - 32].adv;
    return n;
}
static int text(uint32_t *fb, const ui_font_t *f, int x, int y, const char *s, uint32_t fg, uint32_t bg, int maxx, int clip0, int clip1) {
    for (; *s; ++s) {
        if (*s < 32 || *s >= 127) continue;
        const ui_glyph_t *g = &f->g[*s - 32];
        if (x + g->adv > maxx) { for (int k = 0; k < 3; ++k) fill(fb, x + 1 + k * 4, y + f->h - 6, x + 3 + k * 4, y + f->h - 4, fg); break; }
        art(fb, f->px + g->off, g->w, f->h, x, y, fg, bg, clip0, clip1);
        x += g->adv;
    }
    return x;
}
static void wait_ready(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
}
static void present(void) { if (A->dcache_clean) A->dcache_clean(); A->lcd_present(); A->lcd_service(); }
static const ui_art_t *icon(void) { return sys == UI_PS1 ? &i_playstation : sys == UI_GENESIS ? &i_genesis : &i_advance; }
static void nav(uint32_t *fb, const char *title) {
    fill(fb, 0, 0, W, NAV, 0xf7f7f7u);
    fill(fb, 0, NAV, W, NAV + 1, 0xb0b0b0u);
    int tw = text_w(&f_title, title);
    if (sys == UI_N64) {   /* NanoOS N64: no system icon, the title alone */
        text(fb, &f_title, (W - tw) / 2, (NAV - f_title.h) / 2, title, 0x000000u, 0xf7f7f7u, W, 0, H);
        return;
    }
    const ui_art_t *ic = icon();
    int x = (W - tw - ic->w - 10) / 2;
    art(fb, ic->px, ic->w, ic->h, x, (NAV - ic->h) / 2, 0x3a3a3cu, 0xf7f7f7u, 0, H);
    text(fb, &f_title, x + ic->w + 10, (NAV - f_title.h) / 2, title, 0x000000u, 0xf7f7f7u, W, 0, H);
}
static void chevron(uint32_t *fb, int x, int y, uint32_t c, int c0, int c1) {
    for (int k = 0; k < 6; ++k) {
        if (y + k >= c0 && y + k + 2 <= c1) fill(fb, x + k, y + k, x + k + 2, y + k + 2, c);
        if (y + 11 - k >= c0 && y + 13 - k <= c1) fill(fb, x + k, y + 11 - k, x + k + 2, y + 13 - k, c);
    }
}
void ui_init(const struct nanoos_api *api, int system) { A = api; sys = system; }

static int finger(int *x, int *y) {
    A->touch_poll();
    if (A->touch_contacts) {
        struct ngame_touch_contact c[5];
        int n = A->touch_contacts(c, 5);
        if (n > 0) { *x = c[0].x; *y = c[0].y; return 1; }
        return 0;
    }
    if (A->touch->state == 3u || A->touch->state == 4u) { *x = A->touch->x; *y = A->touch->y; return 1; }
    return 0;
}

int ui_menu(const char *title, const char *const *names, const char *const *details, int count) {
    const int top = NAV + 1, view = H - top, content = count * ROW + 40;
    int scroll = 0, held = -1, dragging = 0, down = 0, y0 = 0, s0 = 0, chosen = -1, flash = 0;
    int max_scroll = content > view ? content - view : 0;
    for (;;) {
        nano_input_t in;
        nano_app_poll_input(&in);
        if (in.home_pressed) return -1;
        int tx, ty, t = finger(&tx, &ty);
        if (t && !down) { down = 1; y0 = ty; s0 = scroll; dragging = 0; held = ty >= top ? (ty - top + scroll) / ROW : -1; if (held >= count) held = -1; }
        else if (t && down) {
            int dy = ty - y0;
            if (dy > 8 || dy < -8) { dragging = 1; held = -1; }
            if (dragging) { scroll = s0 - dy; if (scroll < 0) scroll = 0; if (scroll > max_scroll) scroll = max_scroll; }
        } else if (!t && down) { down = 0; if (!dragging && held >= 0) { chosen = held; flash = 1; } held = -1; }

        wait_ready();
        uint32_t *fb = A->lcd_back();
        fill(fb, 0, top, W, H, BG);
        for (int r = 0; r < count; ++r) {
            int y = top + r * ROW - scroll;
            if (y + ROW <= top || y >= H) continue;
            int hot = r == held || r == chosen;
            uint32_t bg = hot ? BLUE : BG;
            fill(fb, 0, y < top ? top : y, W, y + ROW, bg);
            int maxx = W - 36;
            if (details && details[r]) {
                int dw = text_w(&f_body, details[r]);
                text(fb, &f_body, W - 36 - dw, y + (ROW - f_body.h) / 2, details[r], hot ? 0xffffffu : 0x8e8e93u, bg, W, top, H);
                maxx = W - 48 - dw;
            }
            text(fb, &f_body, 18, y + (ROW - f_body.h) / 2, names[r], hot ? 0xffffffu : 0x000000u, bg, maxx, top, H);
            chevron(fb, W - 22, y + ROW / 2 - 6, hot ? 0xffffffu : 0xc7c7ccu, top, H);
            if (!hot && y + ROW - 1 >= top) fill(fb, 18, y + ROW - 1, W, y + ROW, 0xd9d9deu);
        }
        int fy = top + count * ROW - scroll + 12;
        if (fy >= top && fy + f_small.h <= H)
            text(fb, &f_small, 18, fy, "Home: back to NanoOS", 0x8e8e93u, BG, W, top, H);
        nav(fb, title);
        present();
        if (flash && ++flash > 3) {   /* let the highlight show, then go */
            while (finger(&tx, &ty)) A->delay_us(5000);
            return chosen;
        }
    }
}

void ui_message(const char *title, const char *line1, const char *line2) {
    for (int pass = 0; pass < 2; ++pass) {   /* both buffers, so the card stays up */
        wait_ready();
        uint32_t *fb = A->lcd_back();
        fill(fb, 0, NAV + 1, W, H, BG);
        nav(fb, title);
        if (line1) text(fb, &f_body, (W - text_w(&f_body, line1)) / 2, 110, line1, 0x000000u, BG, W, 0, H);
        if (line2) text(fb, &f_small, (W - text_w(&f_small, line2)) / 2, 140, line2, 0x8e8e93u, BG, W, 0, H);
        present();
    }
}

void ui_lines(const char *title, const char *const *lines, int n, uint32_t color) {
    for (int pass = 0; pass < 2; ++pass) {
        wait_ready();
        uint32_t *fb = A->lcd_back();
        fill(fb, 0, NAV + 1, W, H, BG);
        nav(fb, title);
        int y = NAV + 6, fit = (H - y) / (f_small.h + 1);
        for (int i = n > fit ? n - fit : 0; i < n; ++i, y += f_small.h + 1)
            if (lines[i]) text(fb, &f_small, 6, y, lines[i], i == n - 1 ? color : 0x3a3a3cu, BG, W - 4, 0, H);
        present();
    }
}

static char *num(char *p, unsigned v) {
    char t[10]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 10);
    while (n) *p++ = t[--n];
    return p;
}
void ui_hud(uint32_t *fb, unsigned fps, unsigned speed) {
    char s[40], *p = s;
    p = num(p, fps); *p++ = ' '; *p++ = 'f'; *p++ = 'p'; *p++ = 's'; *p++ = ' '; *p++ = ' ';
    p = num(p, speed); *p++ = '%'; *p = 0;
    int tw = text_w(&f_small, s), w = 132, x = (W - w) / 2, y = H - f_small.h - 4;   /* fixed size: no stale edges */
    uint32_t bg = speed >= 98 ? 0x1e7e34u : speed >= 75 ? 0x9a6700u : 0xb02a2au;
    fill(fb, x, y - 1, x + w, H, bg);
    text(fb, &f_small, x + (w - tw) / 2, y + 1, s, 0xffffffu, bg, W, 0, H);
}

int ui_meter(ui_meter_t *m, uint32_t now, uint32_t shown, uint32_t emulated, uint32_t hz100) {
    if (!m->t0) { m->t0 = now; m->shown = shown; m->emulated = emulated; m->fps = 0; m->speed = 0; return 0; }
    uint32_t dt = now - m->t0;
    if (dt < 1000000u) return 0;
    uint32_t ds = shown - m->shown, de = emulated - m->emulated;
    m->fps = (uint32_t)(((uint64_t)ds * 1000000u + dt / 2) / dt);
    /* speed % = emulated frames per second / native rate */
    m->speed = (uint32_t)(((uint64_t)de * 100000000u * 100u / hz100 + dt / 2) / dt);
    m->t0 = now; m->shown = shown; m->emulated = emulated;
    return 1;
}

#include "nano_fs.h"
int ui_library_name(const char *path, int index, char *out, unsigned max) {
    static char buf[4096];
    nano_file_t *f = nano_fs_open(path);
    if (!f) return 0;
    int n = nano_fs_pread(f, 0, buf, sizeof buf - 1);
    nano_fs_close(f);
    if (n <= 0) return 0;
    int line = 0; unsigned k = 0;
    for (int i = 0; i < n; ++i) {
        char c = buf[i];
        if (c == '\n') { if (line == index) break; ++line; continue; }
        if (line == index && c != '\r' && k + 1 < max) out[k++] = c;
    }
    out[k] = 0;
    return line == index && k > 0;
}
void ui_size_text(uint32_t bytes, char *out) {
    uint32_t v = bytes >= (1u << 20) ? (bytes + (1u << 19)) >> 20 : (bytes + 512) >> 10;
    char *p = num(out, v);
    *p++ = ' '; *p++ = bytes >= (1u << 20) ? 'M' : 'K'; *p++ = 'B'; *p = 0;
}
