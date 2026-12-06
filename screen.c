#include "core.h"
#include "video.h"
#include "library.h"
#ifdef NANO_BEACH_TEST
#include "ps1/retail/bridge.h"
#endif
#include "hb_raw_surface.h"
#include "hb_shared.h"
#include "hb_sdk.h"
#include <stdlib.h>
#include <string.h>
#include "../nano-touch.h"
#include "../nano-controls.h"

#ifdef NANO_ADVANCE
#include "battery.h"
static int (*close_core)(void);
static int flush_on_home(void) {
    if (!nano_battery_flush()) return 0;
    return !close_core || close_core();
}
#endif
#if defined(NANO_ADVANCE) || defined(NANO_POCKET)
static bool benchmarking(void) { return nano_video && nano_video->benchmark_pad; }
#endif
static bool wide, running, suppress, has_save;
static uint32_t next_frame, notice_until;
static unsigned pending;
static int w, h, left, gw, gh, nw, nh;
static uint16_t xs[432], ys[432];
static uint32_t *fb;
static bool ui_dirty, ui_starting;
static unsigned ui_keys;
static const uint32_t shell = 0xff000000, white = 0xfffaf8e9, aqua = 0xff66e7d2;
extern const uint8_t *hb_font8x8_glyph(char ch);

static uint32_t *pixel(int x, int y) { return wide ? fb + x * nw + (nw - 1 - y) : fb + y * nw + x; }
static void dot(int x, int y, uint32_t c) {
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h) return;
    if (nano_video) nano_video->dot(wide ? nw-1-y : x,wide ? x : y,c);
    else {
        uint32_t *out = pixel(x,y);
        uint32_t base = x >= left && x < left+gw && y < gh ? *out : shell;
        *out = nano_blend_control(base,c);
    }
}
static void label(int cx, int cy, const char *s, uint32_t c) {
    int x = cx - 4 * (int)strlen(s);
    for (; *s; s++, x += 8) {
        const uint8_t *g = hb_font8x8_glyph(*s);
        for (int j = 0; j < 8; j++)
            for (int i = 0; i < 8; i++)
                if (g[j] & (128u >> i))
                    dot(x + i, cy - 4 + j, c);
    }
}
#include "controller.inc"
static SaveStatus painted_save_status;
#ifdef NANO_PS1_DISC
static bool surface_valid;
static unsigned painted_video_frame, painted_keys;
#endif
static void layout(bool landscape) {
    ui_dirty = true;
    wide = landscape;
    w = wide ? nh : nw;
    h = wide ? nw : nh;
    gw = w;
    gh = gw * screen_height / screen_width;
    if (gh > h) {
        gh = h;
        gw = gh * screen_width / screen_height;
    }
    left = (w - gw) / 2;
    for (int x = 0; x < gw; x++)
        xs[x] = (unsigned)x * screen_width / gw;
    for (int y = 0; y < gh; y++)
        ys[y] = (unsigned)y * screen_height / gh;
    if (nano_video) nano_video->clear(0);
    else for (int i=0;i<nw*nh;++i) fb[i]=shell;
#ifdef NANO_PS1_DISC
    surface_valid = false;
#endif
    arrange_controls();
}
#ifdef NANO_PS1_DISC
static uint32_t high_color[256], low_color[256];
bool nano_fast_video = true;
static uint32_t rgb565(unsigned v) {
    unsigned r=v>>11, g=(v>>5)&63, b=v&31;
    return 0xff000000u | ((r<<3|r>>2)<<16) | ((g<<2|g>>4)<<8) | (b<<3|b>>2);
}
#endif
#ifdef NANO_PS1_DISC
#include "ps1/retail/nano-gl.h"
#endif
static void render(void) {
#ifdef NANO_PS1_DISC
    if (nano_gl_mode) {
        if (nano_video && nano_video->primitives)
            nano_video->primitives(nano_gl_frame.vertices, nano_gl_frame.batches, nano_gl_frame.batch_count,
                                   nano_gl_texels, nano_gl_frame.x, nano_gl_frame.y, nano_gl_frame.w,
                                   nano_gl_frame.h, left, gw, gh, wide);
        return;
    }
#endif
    const uint16_t *src = core_pixels();
    if (nano_video) {
        nano_video->game(src,screen_width,screen_height,stride,left,gw,gh,wide);
        return;
    }
#ifdef NANO_PS1_DISC
    if (nano_fast_video && wide && gw == 320 && gh == 240 && stride == 320) {
        for (int y=0; y<240; ++y) {
            uint32_t *out=pixel(left,y);
            for (int x=0; x<320; ++x) {
                uint16_t v=*src++;
                *out=high_color[v>>8] | low_color[v&255];
                if (x!=319) out+=nw;
            }
        }
        return;
    }
#endif
    for (int y = 0; y < gh; y++) {
        const uint16_t *row = src + ys[y] * stride;
        uint32_t *out = pixel(left, y);
        int step = wide ? nw : 1;
        for (int x = 0; x < gw; x++) {
            uint16_t v = row[xs[x]];
            unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
            out[x * step] =
                0xff000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
        }
    }
}
static void start_game(void) {
    const char *error = core_start();
    size_t save_bytes = 0;
    if (!error && !ps1_demo
#if defined(NANO_ADVANCE) || defined(NANO_POCKET)
        && !benchmarking()
#endif
    ) {
        core_battery(&save_bytes);
        battery_open();
#ifdef NANO_ADVANCE
        close_core = hb_shared->prepare_unload;
        hb_shared->prepare_unload = flush_on_home;
#endif
    }
    has_save = save_bytes > 0;
    save_status = SAVE_IDLE;
    layout(true);
#ifdef NANO_ADVANCE
    if (!error && benchmarking() && nano_video->test_mode != ARCADE_TEST_LIBRARY && nano_battery_cart_id() != 0x57f9e2c8u)
        error = "Goodboy cartridge mismatch";
#endif
    if (error) {
#ifdef NANO_ADVANCE
        if (benchmarking()) hb_fs_write("/Data/Advance/goodboy-error.txt", error, strlen(error));
#endif
        label(w / 2, h / 2, error, white);
        return;
    }
    running = true;
    next_frame = hb_time_uptime_us();
    overlay(0);
#ifdef NANO_PS1_DISC
    if (!ps1_demo)
        label(w / 2, gh / 2, "Starting disc...", white);
#endif
}
void hb_raw_init(int width, int height) {
    if (!hb_raw_fb() && !nano_video) return; /* Module entry supplies GL after raw initialization. */
    nw = width;
    nh = height;
    fb = hb_raw_fb();
#ifdef NANO_PS1_DISC
    for (unsigned i=0;i<256;i++) { high_color[i]=rgb565(i<<8); low_color[i]=rgb565(i); }
#endif
    if (nw < 200 || nw > 240 || nh < 350 || nh > 432)
        return;
#ifdef NANO_ADVANCE
    if (benchmarking() && nano_video->test_mode != ARCADE_TEST_LIBRARY) { start_game(); return; }
#endif
    if (!nano_library_open(NANO_SYSTEM)) start_game();
}
void hb_raw_frame(const hb_spoint_t *touch) {
    if (nano_library_waiting()) {
        if (nano_library_touch(touch)) { start_game(); suppress = true; }
        return;
    }
    if (!running)
        return;
#ifdef NANO_BEACH_TEST
    if (beach_finished()) {
        static bool shown;
        if (!shown) {
            if (nano_video) nano_video->clear(0xff000000);
            else hb_raw_fill(0);
            label(w / 2, h / 2 - 10, beach_result_title(), white);
            label(w / 2, h / 2 + 10, beach_result_status(), white);
            shown = true;
        }
        return;
    }
#endif
    unsigned keys = touch->down ? input(touch->x, touch->y) : 0;
    bool contact = touch->down;
    const hb_touch_snap_t *snap = &hb_shared->touch_snap;
    if (snap->magic == HB_TOUCH_SNAP_MAGIC) {
        for (int i = 1; i < HB_MAX_FINGERS; i++) {
            int status = snap->finger[i][1];
            if (status == 0 || status == 2) {
                keys |= input(snap->finger[i][2], snap->finger[i][3]);
                contact = true;
            }
        }
    } else {
        hb_touch_t slots[HB_MAX_FINGERS];
        hb_touch_drain_all();
        int count = hb_touch_poll_multi(slots);
        for (int i = 0; i < count; i++) {
            if (slots[i].touch_id && (slots[i].status == 0 || slots[i].status == 2)) {
                keys |= input(slots[i].x, slots[i].y);
                contact = true;
            }
        }
    }
    uint32_t now = hb_time_uptime_us();
    if (!contact)
        suppress = false;
    if (!suppress && (keys & (TURN | SAVE))) {
        if (keys & TURN)
            layout(!wide);
        else {
            save_status = battery_write() ? SAVE_OK : SAVE_FAILED;
            notice_until = now + 900000;
        }
        suppress = true;
        pending = 0;
    }
    if (suppress)
        keys = 0;
    pending |= keys;
    if ((int32_t)(now - next_frame) < 0)
        return;
#ifdef NANO_PS1_DISC
    uint32_t period = ps1_demo ? 16683 : retail_period();
#else
    uint32_t period = 16743;
#endif
    if (now - next_frame > period * 2)
        next_frame = now;
    unsigned frame_keys = pending;
#ifdef NANO_PS1_DISC
    if (ps1_demo || !nano_frame_pending())
#endif
        pending = 0;
#if defined(NANO_ADVANCE) || defined(NANO_POCKET)
    if (benchmarking()) frame_keys = keys = nano_video->benchmark_pad();
#endif
    if (!core_frame(frame_keys)) {
        running = false;
        layout(wide);
        label(w / 2, h / 2, "Core stopped", white);
        return;
    }
#ifdef NANO_PS1_DISC
    if (!ps1_demo && nano_frame_pending())
        return;
#endif
    next_frame += period;
    if (save_status != SAVE_IDLE && (int32_t)(now - notice_until) >= 0)
        save_status = SAVE_IDLE;
#ifdef NANO_PS1_DISC
    if (!ps1_demo) {
        unsigned frame = retail_video_frames();
        if (surface_valid && frame == painted_video_frame && keys == painted_keys) {
            retail_frame_complete(false);
            return;
        }
        painted_video_frame = frame;
        painted_keys = keys;
        surface_valid = true;
    }
#endif
    render();
    bool starting=false;
#ifdef NANO_PS1_DISC
    starting=!ps1_demo && !retail_has_picture();
#endif
    if (!nano_video || ui_dirty || ui_keys!=keys || painted_save_status!=save_status || ui_starting!=starting) {
        if (nano_video) nano_video->clear(0);
        overlay(keys);
        if (starting) label(w/2,gh/2,"Starting disc...",white);
        ui_dirty=false; ui_keys=keys; painted_save_status=save_status; ui_starting=starting;
    }
#ifdef NANO_PS1_DISC
    if (!ps1_demo) {
        retail_frame_complete(true);
    }
#endif
}
