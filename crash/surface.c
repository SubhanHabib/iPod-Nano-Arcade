#include "hb_raw_surface.h"
#include "hb_sdk.h"
#include "hb_shared.h"
#include <stdbool.h>
#include "device-test.h"
#define NANO_PS1_DISC 1
#define NANO_FIXED_LANDSCAPE 1
#include "../core.h"
#include "../../nano-controls.h"
#include "../../nano-touch.h"
#include <string.h>
extern int nano_begin(void), nano_step(unsigned), nano_close(void);
extern unsigned crash_error;
extern uint16_t *crash_native_pixels;
extern const uint8_t *hb_font8x8_glyph(char);
static uint32_t *lcd;
static bool running;
static uint32_t next_tick;
static void lcd_dot(int x, int y, uint32_t c) { lcd[x * 240 + 239 - y] = c | 0xff000000; }
static void message(int x, int y, const char *s) {
    for (; *s; s++, x += 8) {
        const uint8_t *r = hb_font8x8_glyph(*s);
        for (int j = 0; j < 8; j++)
            for (int i = 0; i < 8; i++)
                if (r[j] & (128 >> i))
                    lcd_dot(x + i, y + j, 0xeeeeee);
    }
}
static const bool wide = true;
bool ps1_demo = false;
static const int w = 432, h = 240, nw = 240, gh = 240;
static const uint32_t white = 0xfffaf8e9, aqua = 0xff66e7d2;
enum { margin = 56, game_width = 320, game_height = 240 };
// A column contains an 8-bit palette for the controls that overlap gameplay.
// The side rails need painting only on an input change.
static uint8_t ink[game_width][game_height], first[game_width], limit[game_width];
static uint32_t colors[20];
static unsigned color_count, painted = ~0u;
static uint16_t last_meter_frame[256 * 120];
static void dot(int x, int y, uint32_t color) {
    if ((unsigned)x >= w || (unsigned)y >= h) return;
    if ((unsigned)(x-margin) >= game_width) {
        lcd_dot(x,y,nano_blend_control(0xff000000,color));
        return;
    }
    unsigned index = 1;
    while (index <= color_count && colors[index] != color) ++index;
    if (index > color_count) {
        if (index >= sizeof(colors)/sizeof(colors[0])) return;
        colors[index] = color;
        color_count = index;
    }
    unsigned col = x-margin;
    ink[col][y] = index;
    if (y < first[col]) first[col] = y;
    if (y + 1 > limit[col]) limit[col] = y + 1;
}
static void label(int cx, int cy, const char *s, uint32_t color) {
    int x = cx - 4*(int)strlen(s);
    for (; *s; ++s,x+=8) {
        const uint8_t *g=hb_font8x8_glyph(*s);
        for (int y=0; y<8; ++y)
            for (int i=0; i<8; ++i)
                if (g[y] & (128u>>i)) dot(x+i,cy-4+y,color);
    }
}
#include "../controller.inc"

static unsigned native_pad(unsigned keys) {
    static const struct { unsigned ui, c1; } map[] = {
        {UP,0x1000},{RIGHT,0x2000},{DOWN,0x4000},{LEFT,0x8000},
        {PS_TRIANGLE,0x10},{PS_CIRCLE,0x20},{PS_CROSS,0x40},{PS_SQUARE,0x80},
        {PS_L2,1},{PS_R2,2},{PS_L1,4},{PS_R1,8},{SELECT,0x100},{START,0x800}
    };
    unsigned pad = 0;
    for (unsigned i=0; i<sizeof(map)/sizeof(map[0]); ++i)
        if (keys & map[i].ui) pad |= map[i].c1;
    return pad;
}
static void present(unsigned keys) {
    if (keys != painted) {
        // Geometry stays fixed. Repainting replaces each button's fill and symbol.
        overlay(keys);
        painted = keys;
    }
    for (unsigned x=0; x<game_width; ++x) {
        uint32_t *column = lcd + (margin+x)*240;
        unsigned source_x = x*4/5;
        uint32_t *out = column + game_height;
        for (unsigned y=0; y<120; ++y) {
            unsigned c = crash_native_pixels[y*256+source_x];
            uint32_t color=0xff000000 | ((c&0xf800)<<8) | ((c&0x7e0)<<5) | ((c&31)<<3);
            *--out = color;
            *--out = color;
        }
        for (unsigned y=first[x]; y<limit[x]; ++y) {
            unsigned index = ink[x][y];
            if (index) column[239-y] = nano_blend_control(column[239-y],colors[index]);
        }
    }
}
static void failed(void) {
    hb_raw_fill(0);
    message(60, 110,
          crash_error == 3   ? "Import SCES-00344 level data"
          : crash_error == 2 ? "Out of game memory"
                             : "Game data read or engine error");
    if (replay) test_report("engine-stopped");
    nano_close();
}
void hb_raw_init(int w, int h) {
    lcd = hb_raw_fb();
    if (!lcd || w != 240 || h != 432)
        return;
    hb_raw_fill(0);
    hb_shared->prepare_unload = nano_close;
    test_init();
    running = nano_begin();
    if (!running) {
        failed();
        return;
    }
    memset(first,game_height,sizeof(first));
    arrange_controls();
}
void hb_raw_frame(const hb_spoint_t *t) {
    if (!running)
        return;
    uint32_t now = hb_time_uptime_us();
    if (next_tick && (int32_t)(now - next_tick) < 0)
        return;
    /* Preserve the 25 Hz PAL cadence on the resident's 60 Hz heartbeat. */
    if (!next_tick || (uint32_t)(now - next_tick) >= 40000)
        next_tick = now;
    next_tick += 40000;
    unsigned keys = t->down ? input(t->x, t->y) : 0;
    const hb_touch_snap_t *s = &hb_shared->touch_snap;
    if (s->magic == HB_TOUCH_SNAP_MAGIC)
        for (int i = 1; i < HB_MAX_FINGERS; i++) {
            if (s->finger[i][1] == 0 || s->finger[i][1] == 2)
                keys |= input(s->finger[i][2], s->finger[i][3]);
        }
    running = nano_step(replay ? test_pad() : native_pad(keys));
    if (!running) {
        failed();
        return;
    }
    present(keys);
    if (replay) {
        bool changed = beach.active && memcmp(last_meter_frame,crash_native_pixels,sizeof(last_meter_frame));
        test_frame(changed);
        if (beach.active) memcpy(last_meter_frame,crash_native_pixels,sizeof(last_meter_frame));
        if (!replay) message(4, 20, jungle_moved && levels_seen == 5 && beach.done && boxes_missed == 38 ? "DONE" : "CHECK");
    }
}
