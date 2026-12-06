#include "display.h"
#include "../nano-arcade/video.h"
#include "../nano-touch.h"
#include "../nano-controls.h"
#include <stdlib.h>
#include <string.h>

extern const uint8_t *hb_font8x8_glyph(char c);
static uint32_t *fb;
static bool wide;
static int native_w, w, h, game_w, game_h, left;
static Point pad, face[3], start, rotate;
static unsigned xmap[432], mapped_width;
static const uint32_t shell = 0xff000000, white = 0xfffaf7e9, pressed = 0xff55dfd0;
static const uint8_t buttons[] = {GEN_A, GEN_B, GEN_C};
static int radius;
static int last_controls;


static uint32_t *pixel(int x, int y) {
    return wide ? fb + x * native_w + native_w - 1 - y : fb + y * native_w + x;
}

void nano_display(uint32_t *pixels, int nw, int nh, bool landscape) {
    fb = pixels;
    native_w = nw;
    wide = landscape;
    w = wide ? nh : nw;
    h = wide ? nw : nh;
    game_w = w < h * 4 / 3 ? w : h * 4 / 3;
    game_h = game_w * 3 / 4;
    left = (w - game_w) / 2;
    mapped_width = 0;
    last_controls = -1;
    radius = wide ? 19 : 20;
    pad = (Point){NANO_CORNER_MARGIN + 45, h - 1 - NANO_CORNER_MARGIN - 45};
    int cx = w - 1 - NANO_CORNER_MARGIN - radius;
    int ay = h - 1 - NANO_CORNER_MARGIN - radius;
    face[0] = (Point){cx - (wide ? 55 : 61), ay};
    face[1] = (Point){cx - (wide ? 27 : 30), ay - 31};
    face[2] = (Point){cx, ay - 62};
    rotate = (Point){wide ? NANO_RAIL_X : w/2, nano_rotate_y(wide,h,game_h)};
    start = (Point){w/2, NANO_SYSTEM_Y};
    if (nano_video) nano_video->clear(0);
    else for (int i=0;i<nw*nh;++i) fb[i]=shell;
}
bool nano_landscape(void) {
    return wide;
}

/* PicoDrive draws RGB565 lines. The GL launcher scales them; the raw surface path
   is only used by the standalone simulator check. */
void nano_present(const uint16_t *pixels, unsigned sw, unsigned sh, unsigned stride) {
    if (nano_video) {
        nano_video->game(pixels, sw, sh, stride, left, game_w, game_h, wide);
        return;
    }
    if (sw != mapped_width) {
        for (int x = 0; x < game_w; ++x)
            xmap[x] = (unsigned)x * sw / game_w;
        mapped_width = sw;
    }
    for (int y = 0; y < game_h; ++y) {
        const uint16_t *src = pixels + (unsigned)y * sh / game_h * stride;
        for (int x = 0; x < game_w; ++x) {
            unsigned v = src[xmap[x]], r = v >> 11, g = (v >> 5) & 63, b = v & 31;
            *pixel(left + x, y) = 0xff000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
        }
    }
}

static void dot(int x, int y, uint32_t color, bool translucent) {
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h)
        return;
    if (nano_video) {
        nano_video->dot(wide ? native_w-1-y : x,wide ? x : y,color);
        return;
    }
    uint32_t *p = pixel(x,y);
    uint32_t base = x >= left && x < left+game_w && y < game_h ? *p : shell;
    *p = translucent ? nano_blend_control(base,color) : color;
}
static void text(int cx, int cy, const char *s, uint32_t color, int scale) {
    int x = cx - (int)strlen(s) * 4 * scale, y = cy - 4 * scale;
    for (; *s; ++s, x += 8 * scale) {
        const uint8_t *glyph = hb_font8x8_glyph(*s);
        for (int j = 0; j < 8 * scale; ++j)
            for (int i = 0; i < 8 * scale; ++i)
                if (glyph[j / scale] & (0x80u >> (i / scale)))
                    dot(x + i, y + j, color, false);
    }
}
void nano_message(const char *first, const char *second) {
    text(w / 2, h / 2 - 10, first, white, 1);
    text(w / 2, h / 2 + 12, second, white, 1);
}
static void disc(Point center, int radius, uint32_t color) {
    for (int y=-radius; y<=radius; ++y)
        for (int x=-radius; x<=radius; ++x)
            if (x*x+y*y <= radius*radius) dot(center.x+x,center.y+y,color,true);
}
void nano_controls(uint8_t held) {
    if (nano_video && last_controls==held) return;
    last_controls=held;
    disc(pad, 45, NANO_CONTROL_FILL);
    // The four solid chevrons remain legible over both sky and foliage.
    for (int arm = 0; arm < 4; ++arm) {
        const uint8_t bit = (uint8_t[]){GEN_UP, GEN_RIGHT, GEN_DOWN, GEN_LEFT}[arm];
        for (int y = 0; y < 10; ++y)
            for (int x = -y; x <= y; ++x) {
                if (y > 4 && abs(x) < y - 4)
                    continue;
                int a = x, b = -32 + y;
                for (int i = 0; i < arm; ++i) {
                    int t = a;
                    a = -b;
                    b = t;
                }
                dot(pad.x + a, pad.y + b, (held & bit) ? pressed : white, false);
            }
    }
    for (int i = 0; i < 3; ++i) {
        disc(face[i], radius, (held & buttons[i]) ? NANO_CONTROL_PRESSED : NANO_CONTROL_FILL);
        char label[2] = {(char)('A' + i), 0};
        text(face[i].x, face[i].y, label, white, 2);
    }
    disc(rotate, NANO_ROTATE_RADIUS, NANO_ROTATE_FILL);
    for (int y=0; y<15; ++y)
        for (int x=0; x<15; ++x)
            if (nano_rotate_glyph[y] & (0x4000u>>x)) dot(rotate.x+x-7,rotate.y+y-7,NANO_ROTATE_INK,false);
    for (int y=-NANO_SYSTEM_RY; y<=NANO_SYSTEM_RY; ++y)
        for (int x=-24; x<=24; ++x)
            dot(start.x+x,start.y+y,(held&GEN_START) ? NANO_CONTROL_PRESSED : NANO_CONTROL_FILL,true);
    const char *name="START";
    for (int i=0;name[i];++i) {
        const uint8_t *rows=nano_system_letter(name[i]);
        for (int y=0;y<7;++y)
            for (int x=0;x<5;++x)
                if (rows[y] & (16u>>x)) dot(start.x-14+i*6+x,start.y-3+y,white,false);
    }
}
uint8_t nano_input(const Point *native_points, int count, bool *turn) {
    uint8_t keys = 0;
    *turn = false;
    for (int i = 0; i < count; ++i) {
        Point p = native_points[i];
        if (wide)
            p = (Point){p.y, native_w - 1 - p.x};
        int x = p.x - pad.x, y = p.y - pad.y, ax = abs(x), ay = abs(y);
        int best = nano_touch_score(x, y, 45, 45, false);
        uint8_t key = 0;
        if (ax >= 7 && 2 * ax >= ay) key |= x > 0 ? GEN_RIGHT : GEN_LEFT;
        if (ay >= 7 && 2 * ay >= ax) key |= y > 0 ? GEN_DOWN : GEN_UP;
        int score = nano_padded_score(p.x - start.x, p.y - start.y, 24, NANO_SYSTEM_RY, true, 34);
        if (score < best) { best = score; key = GEN_START; }
        for (int j = 0; j < 3; ++j) {
            score = nano_padded_score(p.x - face[j].x, p.y - face[j].y, radius, radius, false, 42);
            if (score < best) { best = score; key = buttons[j]; }
        }
        score = nano_touch_score(p.x - rotate.x, p.y - rotate.y, NANO_ROTATE_RADIUS, NANO_ROTATE_RADIUS, false);
        if (nano_touch_command_score(score) < best) *turn = true;
        else if (best != NANO_TOUCH_MISS) keys |= key;
    }
    return keys;
}
