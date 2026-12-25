/* NanoOS game kit: what every emulator app shares on top of its core.
 *   - landscape and portrait touch layouts (arcade_pad.h), with a menu button
 *   - portrait picture blits (RGB565 -> the 240x432 panel, rows written in order)
 *   - the pause menu: Resume, Screen orientation, FPS stats: On/Off, Exit game
 * Include once, from the app's main file. The app keeps its own landscape blit.
 *
 *   gk_init(api, "PlayStation", audio_pause);
 *   ap_layout_ps1(&gk.land, ...); ap_layout_ps1_portrait(&gk.port, ...);
 *   loop: keys = gk_touch(&n, &menu); if (menu && gk_menu() == GK_EXIT) break;
 *         landscape: app blit, ap_clear_outside, gk_controls(fb, keys, base_fn)
 *         portrait:  gk_blit_* into rows, gk_controls(fb, keys, 0)
 *         gk_hud_frames(fb, frames_run, frames_presented, hz100)   (FPS stats, when on)
 *
 * Settings live in RAM for the session (see GK_* defaults below); Arcade keeps them.
 * In-game saves: saves.h. */
#pragma once
#include <stdint.h>
#include "nano_app.h"
#include "arcade_pad.h"
#include "../nano-ui/ui_art.h"

#ifndef GK_FPS_DEFAULT
#define GK_FPS_DEFAULT 0       /* FPS stats off (menu: FPS stats) */
#endif
#ifndef GK_TILT_DEFAULT
#define GK_TILT_DEFAULT 0       /* tilt steering off */
#endif
#ifndef GK_DEBUG_DEFAULT
#define GK_DEBUG_DEFAULT 0      /* Debug info off: no speed page on exit, no profiling */
#endif
#ifndef GK_PORTRAIT_DEFAULT
#define GK_PORTRAIT_DEFAULT 0   /* start in landscape */
#endif

enum { GK_RESUME = 0, GK_EXIT = 1 };

/* Tilt steering: tilt.h (written with the accelerometer driver) provides
 *   int tilt_lr(int portrait);   -1 = tilted left, +1 = right, 0 = level or no sensor
 * for the screen orientation in use, dead zone included. Until it exists, no tilt. */
#if defined(__has_include)
#if __has_include("tilt.h")
#include "tilt.h"
#define GK_HAVE_TILT 1
#endif
#endif
#ifndef GK_HAVE_TILT
static inline int tilt_lr(int portrait) { (void)portrait; return 0; }
#endif

typedef struct {
    const struct nanoos_api *A;
    struct ngame_launch *L;                    /* launched by Arcade (kernel API v33), else 0 */
    uint8_t tilt_stick;                        /* the core reads Tilt: Analogue itself (gk_tilt_analog): no left-right keys then */
    uint8_t sound, tilt_on;                    /* sound: Arcade's Sound setting; tilt_on: 1 left-right, 2 analogue */
    const char *title;
    uint8_t portrait, fps, tilt, debug;     /* debug: speed page on exit, per-frame profiling */
    void (*on_debug)(int on);                  /* app: called when Debug info flips */
    void (*draw_extra)(uint32_t *fb);          /* app: drawn after the buttons (N64 stick); */
    uint32_t extra_key;                        /*   portrait redraws when this changes */
    ap_layout land, port;                      /* the app fills both */
    int pic_y, pic_h;                          /* portrait picture rows */
    uint32_t gen;                              /* bumps when every buffer must be redrawn */
    struct { uint32_t *fb; unsigned keys; uint32_t gen, extra; } cache[3];
    unsigned cache_next;
    int prev_id[5], prev_n, menu_touch;        /* touches seen last poll */
    void (*pause)(int paused);                 /* app: 1 = silence audio, 0 = resume */
    void (*save)(void);                        /* saves.h: write the game's save now */
    const char *save_note;                     /* saves.h: why saving does not work, or 0 */
    uint32_t paused_us;                        /* total time spent in the menu */
} gk_state;
static gk_state gk;

static inline void gk_invalidate(void) { ++gk.gen; }
static inline void gk_init(const struct nanoos_api *api, const char *title, void (*pause)(int)) {
    memset(&gk, 0, sizeof gk);
    gk.A = api; gk.title = title; gk.pause = pause;
    gk.portrait = GK_PORTRAIT_DEFAULT; gk.fps = GK_FPS_DEFAULT; gk.tilt = GK_TILT_DEFAULT; gk.debug = GK_DEBUG_DEFAULT; gk.gen = 1;
    gk.sound = 1; gk.tilt_on = 1;
    /* Arcade: its settings for this game replace the defaults */
    struct ngame_launch *L = api && NGAME_API_TABLE(api) >= 33 && api->launch && api->launch->magic == NGAME_LAUNCH_MAGIC ? api->launch : 0;
    if (L && L->from && L->content[0]) {
        gk.L = L;
        gk.portrait = L->opts[NGAME_OPT_SCREEN] == 1; gk.fps = L->opts[NGAME_OPT_FPS] != 0;
        gk.tilt = L->opts[NGAME_OPT_TILT] <= 2 ? (uint8_t)L->opts[NGAME_OPT_TILT] : 0;
        gk.debug = L->opts[NGAME_OPT_DEBUG] != 0; gk.sound = L->opts[NGAME_OPT_SOUND] != 0;
        if (gk.tilt) gk.tilt_on = gk.tilt;
#ifdef GK_HAVE_TILT
        if (gk.tilt) tilt_center();   /* the way the iPod is held at the start is level */
#endif
    }
}
/* ---------- Arcade (gameabi.h struct ngame_launch) ----------
 * A core started by Arcade plays gk_arcade() (a full path) and skips its own picker:
 *   if (gk_arcade()) { r = -1; for (i...) if (gk_arcade_is(path[i])) r = i;
 *                      if (r < 0) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return 0; } }
 * Started standalone, gk_arcade() is 0 and nothing changes. */
static inline const char *gk_arcade(void) { return gk.L ? gk.L->content : 0; }
static inline int gk_arcade_is(const char *path) { return gk.L && path && !strcmp(gk.L->content, path); }
static inline void gk_arcade_exit(int code) { if (gk.L) gk.L->exit = code; }
/* status cards ("Starting", "Loading...", the load log): standalone, or Arcade with Debug info on;
 * otherwise Arcade's loading screen stays up until the game draws */
static inline int gk_status_screens(void) { return !gk.L || gk.debug; }
static inline unsigned gk_arcade_opt(unsigned i, unsigned dflt) { return gk.L && i < NGAME_OPT_N ? gk.L->opts[i] : dflt; }
/* Sound Off (Arcade): the core's stream never starts (it paces by the clock either way) */
static inline int gk_audio_start(const int16_t *ring, uint32_t frames, uint32_t rate, int stereo) {
    return gk.sound ? nano_app_audio_start(ring, frames, rate, stereo) : 0;
}
#define nano_app_audio_start gk_audio_start
static inline int gk_portrait(void) { return gk.portrait; }
static inline const ap_layout *gk_pad(void) { return gk.portrait ? &gk.port : &gk.land; }
/* where the portrait picture is (rows y .. y + h - 1); everything else is controls */
static inline void gk_set_portrait_picture(int y, int h) {
    if (y != gk.pic_y || h != gk.pic_h) { gk.pic_y = y; gk.pic_h = h; gk_invalidate(); }
}

/* ---------- touch ---------- */
/* Polls the panel (and the tilt sensor when tilt steering is on): returns the game keys held; *menu = 1 when a new tap landed on the
 * menu button. A finger that slides onto the button from a game key does not count. */
/* Polls the panel; leaves the contacts that are not on the menu button in c (landscape frame,
 * as ap_input takes them) and returns their count. *menu = 1 when a new tap landed on the
 * menu button; a finger that slides onto it from a game key does not count. */
static inline int gk_poll(struct ngame_touch_contact c[5], int *menu) {
    const struct nanoos_api *A = gk.A;
    A->touch_poll();
    int n = A->touch_contacts ? A->touch_contacts(c, 5) : 0;
    if (!A->touch_contacts && (A->touch->state == 3u || A->touch->state == 4u)) { c[0].id = -1; c[0].x = A->touch->x; c[0].y = A->touch->y; n = 1; }
    if (n > 5) n = 5;
    if (n < 0) n = 0;
    const ap_layout *L = gk_pad();
    int on_menu = 0, fresh = 0, kept = 0, ids[5];
    for (int i = 0; i < n; ++i) {
        ids[i] = c[i].id;
        if (ap_on_menu(L, c[i].x, c[i].y)) {
            int seen = 0;
            for (int j = 0; j < gk.prev_n; ++j) if (gk.prev_id[j] == c[i].id && c[i].id >= 0) seen = 1;
            on_menu = 1; if (!seen) fresh = 1;
            continue;
        }
        c[kept++] = c[i];
    }
    if (menu) *menu = on_menu && fresh && !gk.menu_touch;
#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_MENU_MS)
    {   /* NanoEmu screenshots only (no touch there): open the menu once, GK_EMU_MENU_MS in */
        static uint32_t t0; static int done;
        if (!t0) t0 = A->usec() | 1u;
        if (menu && !done && A->usec() - t0 > GK_EMU_MENU_MS) { done = 1; *menu = 1; }
    }
#endif
    gk.menu_touch = on_menu;
    gk.prev_n = n;
    for (int i = 0; i < n; ++i) gk.prev_id[i] = ids[i];
    return kept;
}
/* tilt steering: -1 left, +1 right, 0 none (always 0 while the menu switch is off) */
static inline int gk_tilt(void) { return gk.tilt ? tilt_lr(gk.portrait) : 0; }
/* Analogue tilt (Arcade's Tilt: Analogue, for a core with a stick): -full..full from the
 * sideways tilt past a 5 degree dead zone, full at 30 degrees; 0 unless the mode is 2. */
static inline int gk_tilt_analog(int full) {
#ifdef GK_HAVE_TILT
    static int last;
    if (gk.tilt != 2) return 0;
    int32_t right;   /* the same axis, sign and centre as tilt_lr (tilt.h) */
    int r = tilt_right(gk.portrait ? NANO_ORIENT_PORTRAIT : NANO_ORIENT_LANDSCAPE, &right);
    if (r == -2) return 0;
    if (r) return tilt_want_center ? (last = 0) : last;   /* centring: level until a fresh sample */
    int32_t m = right < 0 ? -right : right;
    m = m <= 87 ? 0 : m >= 500 ? full : (m - 87) * full / 413;
    return last = (int)(right < 0 ? -m : m);
#else
    (void)full; return 0;
#endif
}
/* landscape touch -> the current orientation's coordinates */
static inline void gk_logical(int lx, int ly, int *x, int *y) {
    if (gk.portrait) { *x = AP_PW - 1 - ly; *y = lx; } else { *x = lx; *y = ly; }
}
/* Returns the game keys held (touch, and tilt when tilt steering is on); *n_out = fingers down. */
static inline unsigned gk_touch(int *n_out, int *menu) {
    struct ngame_touch_contact c[5];
    int n = gk_poll(c, menu);
    const ap_layout *L = gk_pad();
    unsigned k = 0;
    for (int i = 0; i < n; ++i) k |= ap_input(L, c[i].x, c[i].y);
    int t = gk.tilt == 2 && gk.tilt_stick ? 0 : gk_tilt();
    k |= t < 0 ? L->left : t > 0 ? L->right : 0u;
#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_PRESS_MS)
    {   /* NanoEmu screenshots only (no touch there): from GK_EMU_PRESS_MS in, tap each button in
         * turn (150 ms every 700 ms) to get past title screens; with GK_EMU_RIGHT_MS, from then on
         * hold Right and tap only the first button (a side-scroller runs and jumps) */
        static uint32_t t0;
        if (!t0) t0 = gk.A->usec() | 1u;
        uint32_t ms = (gk.A->usec() - t0) / 1000u;
        if (ms > GK_EMU_PRESS_MS && ms % 700u < 150u && L->n) {
#ifdef GK_EMU_RIGHT_MS
            if (ms > GK_EMU_RIGHT_MS) k |= L->b[0].key; else
#endif
            k |= L->b[(ms / 700u) % L->n].key;
        }
#ifdef GK_EMU_RIGHT_MS
        if (ms > GK_EMU_RIGHT_MS) k |= L->right;
#endif
    }
#endif
    if (n_out) *n_out = n + gk.menu_touch;
    return k;
}

/* ---------- controls ---------- */
/* Landscape: draws over the game picture every frame (base: the picture's pixel in cached
 * RAM, or 0 to read the frame buffer). Portrait: the controls sit on black below the
 * picture, so a buffer is only redrawn when the keys held or the layout changed. */
/* Landscape is replayed from runs recorded once per layout (arcade_pad.h ap_record); a
 * layout that does not fit in GK_RUNS is drawn directly. */
#ifndef GK_RUNS
#define GK_RUNS 2560
#endif
static ap_run gk_runs[GK_RUNS];
static struct { ap_layout land; unsigned n_draw, n; bool valid, ok; } gk_rec;
static inline void gk_controls(uint32_t *fb, unsigned keys, uint32_t (*base)(int x, int y)) {
    if (!gk.portrait) {
        if (!gk_rec.valid || memcmp(&gk_rec.land, &gk.land, sizeof gk.land)) {
            memcpy(&gk_rec.land, &gk.land, sizeof gk.land);
            ap_rec = gk_runs; ap_rec_cap = GK_RUNS; ap_rec_n = 0; ap_rec_full = false;
            ap_draw(0, &gk.land, 0);
            gk_rec.n_draw = ap_rec_n;
            ap_menu_icon(0, &gk.land, false);
            gk_rec.n = ap_rec_n;
            ap_rec = 0;
            gk_rec.ok = !ap_rec_full; gk_rec.valid = true;
        }
        ap_base_fn = base;
        if (gk_rec.ok) {
            ap_use(&gk.land);
            ap_replay(fb, gk_runs, gk_runs + gk_rec.n_draw, keys);
            if (gk.draw_extra) gk.draw_extra(fb);
            ap_replay(fb, gk_runs + gk_rec.n_draw, gk_runs + gk_rec.n, keys);
        } else {
            ap_draw(fb, &gk.land, keys);
            if (gk.draw_extra) gk.draw_extra(fb);
            ap_menu_icon(fb, &gk.land, false);
        }
        ap_base_fn = 0;
        return;
    }
    for (unsigned i = 0; i < 3; ++i)
        if (gk.cache[i].fb == fb && gk.cache[i].gen == gk.gen && gk.cache[i].keys == keys && gk.cache[i].extra == gk.extra_key) return;
    ap_clear_rows(fb, 0, gk.pic_y);
    ap_clear_rows(fb, gk.pic_y + gk.pic_h, AP_PH);
    ap_base_black = true;
    ap_draw(fb, &gk.port, keys);
    if (gk.draw_extra) gk.draw_extra(fb);
    ap_menu_icon(fb, &gk.port, false);
    ap_base_black = false;
    unsigned slot = 3;
    for (unsigned i = 0; i < 3; ++i) if (gk.cache[i].fb == fb) slot = i;
    if (slot == 3) { slot = gk.cache_next; gk.cache_next = (gk.cache_next + 1) % 3; }
    gk.cache[slot].fb = fb; gk.cache[slot].keys = keys; gk.cache[slot].gen = gk.gen; gk.cache[slot].extra = gk.extra_key;
}
/* FPS stats. The app passes running totals; the kit measures them over each second of play
 * (menu time left out):
 *   emulated: frames the emulator has run (the game's own frames: VIs / vblanks for N64 / PS1)
 *   shown:    frames presented to the screen (skipped frames are not counted)
 *   hz100:    the game's frame rate x100 (6000 / 5994 NTSC, 5000 PAL, 5973 GB/GBA)
 * gk_meter.speed (%), .game_fps and .screen_fps hold the last second; .gen bumps when they change. */
typedef struct { uint32_t t0, e0, s0, gen; unsigned speed, game_fps, screen_fps; } gk_meter_state;
static gk_meter_state gk_meter;
static inline void gk_meter_count(uint32_t emulated, uint32_t shown, unsigned hz100) {
    uint32_t now = gk.A->usec() - gk.paused_us;
    gk_meter_state *m = &gk_meter;
    if (!m->t0) { m->t0 = now | 1u; m->e0 = emulated; m->s0 = shown; return; }
    uint32_t dt = now - m->t0;
    if (dt < 1000000u) return;
    uint32_t e = emulated - m->e0, f = shown - m->s0;
    m->game_fps = (unsigned)(((uint64_t)e * 1000000u + dt / 2) / dt);
    m->screen_fps = (unsigned)(((uint64_t)f * 1000000u + dt / 2) / dt);
    m->speed = hz100 ? (unsigned)(((uint64_t)e * 10000000000ull / hz100 + dt / 2) / dt)   /* e/dt over hz100/100, in % */ : 0;
    m->t0 = now | 1u; m->e0 = emulated; m->s0 = shown; ++m->gen;
}
/* the box from gk_meter (count first); MHz only with Debug info on */
static inline void gk_hud_meter(uint32_t *fb) {
    if (gk.fps) ap_hud3_at(fb, gk_pad(), gk_meter.speed, gk_meter.game_fps, gk_meter.screen_fps, gk.debug ? ap_cpu_mhz() : 0);
}
/* count and draw in one call */
static inline void gk_hud_frames(uint32_t *fb, uint32_t emulated, uint32_t shown, unsigned hz100) {
    gk_meter_count(emulated, shown, hz100);
    gk_hud_meter(fb);
}
/* the app measures: speed %, game fps, screen fps */
static inline void gk_hud3(uint32_t *fb, unsigned speed, unsigned game_fps, unsigned screen_fps) {
    if (gk.fps) ap_hud3_at(fb, gk_pad(), speed, game_fps, screen_fps, gk.debug ? ap_cpu_mhz() : 0);
}
/* the old call (one fps for game and screen) */
static inline void gk_hud(uint32_t *fb, unsigned fps, unsigned speed) {
    gk_hud3(fb, speed, fps, fps);
}

/* ---------- portrait blits: RGB565 source -> panel rows (each row 240 contiguous words) ---------- */
#define GK_565(p) (0xff000000u | ((p) >> 11 & 31u) << 19 | ((p) >> 13 & 7u) << 16 | ((p) >> 5 & 63u) << 10 | ((p) >> 9 & 3u) << 8 | ((p) & 31u) << 3 | ((p) >> 2 & 7u))
/* 565 average of two pixels (per channel, rounding down) */
#define GK_AVG565(a, b) (((((a) ^ (b)) & 0xf7deu) >> 1) + ((a) & (b)))
/* 320 wide -> 240: each 4 source pixels give 3 (p0, avg(p1, p2), p3); rows: 0, 1, 3 of
 * every 4. rows = output rows (180 for 240 lines, 168 for 224). src 4-byte aligned. */
static inline void gk_blit_p43(uint32_t *fb, const uint16_t *src, unsigned pitch, int dst_y, unsigned rows) {
    uint32_t *o = fb + dst_y * AP_PW;
    for (unsigned py = 0; py < rows; ++py) {
        unsigned sy = (py * 4u + 1u) / 3u;   /* 0, 1, 3, 4, 5, 7 ... */
        const uint32_t *s = (const uint32_t *)(src + sy * pitch);
        for (unsigned k = 0; k < 80; ++k, s += 2, o += 3) {
            uint32_t w0 = s[0], w1 = s[1], p0 = w0 & 0xffffu, p1 = w0 >> 16, p2 = w1 & 0xffffu, p3 = w1 >> 16;
            uint32_t m = GK_AVG565(p1, p2);
            o[0] = GK_565(p0); o[1] = GK_565(m); o[2] = GK_565(p3);
        }
    }
}
/* 240 wide, 1:1 (GBA) */
static inline void gk_blit_p11(uint32_t *fb, const uint16_t *src, unsigned pitch, int dst_y, unsigned rows) {
    uint32_t *o = fb + dst_y * AP_PW;
    for (unsigned py = 0; py < rows; ++py) {
        const uint32_t *s = (const uint32_t *)(src + py * pitch);
        for (unsigned k = 0; k < 120; ++k, o += 2) {
            uint32_t w = s[k], p0 = w & 0xffffu, p1 = w >> 16;
            o[0] = GK_565(p0); o[1] = GK_565(p1);
        }
    }
}
/* any sw x sh -> 240 x rows, nearest neighbour (Genesis H32 and the like) */
static inline void gk_blit_pscaled(uint32_t *fb, const uint16_t *src, unsigned pitch, unsigned sw, unsigned sh, int dst_y, unsigned rows) {
    static uint16_t xt[AP_PW]; static unsigned xt_w;
    if (xt_w != sw) { for (unsigned i = 0; i < AP_PW; ++i) xt[i] = (uint16_t)(i * sw / AP_PW); xt_w = sw; }
    uint32_t *o = fb + dst_y * AP_PW;
    for (unsigned py = 0; py < rows; ++py) {
        const uint16_t *s = src + (py * sh / rows) * pitch;
        for (unsigned i = 0; i < AP_PW; i += 4, o += 4) {
            uint32_t a = s[xt[i]], b = s[xt[i + 1]], c = s[xt[i + 2]], d = s[xt[i + 3]];
            o[0] = GK_565(a); o[1] = GK_565(b); o[2] = GK_565(c); o[3] = GK_565(d);
        }
    }
}

/* any sw x sh ARGB picture -> 240 x rows, nearest; pixel (x, y) = src[x * xs + y * ys]
 * (Game Boy: column-major, xs = 144, ys = 1) */
static inline void gk_blit_p32(uint32_t *fb, const uint32_t *src, unsigned xs, unsigned ys, unsigned sw, unsigned sh, int dst_y, unsigned rows) {
    static uint32_t xt[AP_PW]; static unsigned xt_w, xt_s;
    if (xt_w != sw || xt_s != xs) { for (unsigned i = 0; i < AP_PW; ++i) xt[i] = i * sw / AP_PW * xs; xt_w = sw; xt_s = xs; }
    uint32_t *o = fb + dst_y * AP_PW;
    for (unsigned py = 0; py < rows; ++py) {
        const uint32_t *s = src + (py * sh / rows) * ys;
        for (unsigned i = 0; i < AP_PW; i += 4, o += 4) {
            o[0] = s[xt[i]] | 0xff000000u; o[1] = s[xt[i + 1]] | 0xff000000u;
            o[2] = s[xt[i + 2]] | 0xff000000u; o[3] = s[xt[i + 3]] | 0xff000000u;
        }
    }
}
/* any sw x sh 8-bit picture through a 256-entry ARGB palette -> 240 x rows, nearest (NES) */
static inline void gk_blit_p8(uint32_t *fb, const uint8_t *src, unsigned pitch, const uint32_t *pal, unsigned sw, unsigned sh, int dst_y, unsigned rows) {
    static uint16_t xt[AP_PW]; static unsigned xt_w;
    if (xt_w != sw) { for (unsigned i = 0; i < AP_PW; ++i) xt[i] = (uint16_t)(i * sw / AP_PW); xt_w = sw; }
    uint32_t *o = fb + dst_y * AP_PW;
    for (unsigned py = 0; py < rows; ++py) {
        const uint8_t *s = src + (py * sh / rows) * pitch;
        for (unsigned i = 0; i < AP_PW; i += 4, o += 4) {
            o[0] = pal[s[xt[i]]]; o[1] = pal[s[xt[i + 1]]]; o[2] = pal[s[xt[i + 2]]]; o[3] = pal[s[xt[i + 3]]];
        }
    }
}

/* ---------- drawing for the menu, in the current orientation ---------- */
static inline int gk_w(void) { return gk.portrait ? AP_PW : AP_W; }
static inline int gk_h(void) { return gk.portrait ? AP_PH : AP_H; }
static inline uint32_t *gk_at(uint32_t *fb, int x, int y) { return gk.portrait ? fb + y * AP_PW + x : fb + x * AP_H + AP_H - 1 - y; }
static inline void gk_fill(uint32_t *fb, int x0, int y0, int x1, int y1, uint32_t c) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > gk_w()) x1 = gk_w(); if (y1 > gk_h()) y1 = gk_h();
    c |= 0xff000000u;
    if (gk.portrait) { for (int y = y0; y < y1; ++y) { uint32_t *p = fb + y * AP_PW; for (int x = x0; x < x1; ++x) p[x] = c; } }
    else { for (int x = x0; x < x1; ++x) { uint32_t *p = gk_at(fb, x, y1 - 1); for (int y = y0; y < y1; ++y) *p++ = c; } }
}
/* filled rounded rectangle [x0, x1) x [y0, y1), corner radius r */
static inline void gk_rrect(uint32_t *fb, int x0, int y0, int x1, int y1, int r, uint32_t c) {
    for (int y = y0; y < y1; ++y) {
        int dy = y < y0 + r ? y0 + r - y : y >= y1 - r ? y - (y1 - r - 1) : 0, in = 0;
        if (dy) { while (in < r && (r - in) * (r - in) + dy * dy > r * r) ++in; }
        gk_fill(fb, x0 + in, y, x1 - in, y + 1, c);
    }
}
static inline uint32_t gk_mix(uint32_t fg, uint32_t bg, unsigned lv) {   /* lv 0..3 */
    uint32_t r = 0xff000000u;
    for (int s = 0; s < 24; s += 8) {
        int f = (int)(fg >> s & 255), b = (int)(bg >> s & 255);
        r |= (uint32_t)(b + (f - b) * (int)lv / 3) << s;
    }
    return r;
}
static inline int gk_text_w(const ui_font_t *f, const char *s) {
    int n = 0;
    for (; *s; ++s) if (*s >= 32 && *s < 127) n += f->g[*s - 32].adv;
    return n;
}
static inline int gk_text(uint32_t *fb, const ui_font_t *f, int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    for (; *s; ++s) {
        if (*s < 32 || *s >= 127) continue;
        const ui_glyph_t *g = &f->g[*s - 32];
        for (int j = 0; j < f->h; ++j)
            for (int i = 0; i < g->w; ++i) {
                int k = j * g->w + i, v = f->px[g->off + (k >> 2)] >> ((k & 3) * 2) & 3;
                if (v && (unsigned)(x + i) < (unsigned)gk_w() && (unsigned)(y + j) < (unsigned)gk_h()) *gk_at(fb, x + i, y + j) = gk_mix(fg, bg, (unsigned)v);
            }
        x += g->adv;
    }
    return x;
}

/* ---------- the pause menu ----------
 * Arcade's look (v3 mock): a dark rounded sheet over the dimmed game. An info block (the
 * console's tile with its pad, "PAUSED · GB", the game's title), Settings-style grouped rows
 * (Screen orientation, Tilt steering, FPS stats, Debug info; then Game settings >), and two
 * pills, Resume and Exit game. Landscape: info and pills in a 124 px left column, the rows on
 * the right. Portrait: info on top, rows, then the pills at the bottom. Items act when the
 * finger lifts on them; the one under the finger is highlighted. Taps go by hit rectangles
 * (gk_item_hit) larger than what is drawn: whole rows out to the sheet's edges, the pills
 * across their column, gaps split between neighbours, so no tap lands between two items. */
#include "gk_art.h"
enum { GK_I_RESUME, GK_I_SCREEN, GK_I_FPS, GK_I_TILT, GK_I_DEBUG, GK_I_EXIT, GK_I_SETTINGS, GK_ITEMS };
#define GK_BG 0x0b0b0du
#define GK_GROUP 0x1c1c1fu
#define GK_DIV 0x2a2a2eu
#define GK_GREY 0x8e8e93u
#define GK_PRESS 0x2c2c30u
#define GK_ROW_H 36
/* Debug info is listed only when the app has something to switch (gk.on_debug set) */
/* Game settings (back to Arcade's settings for this game) only when Arcade started the game */
static inline int gk_item_shown(int i) { return (i != GK_I_DEBUG || gk.on_debug) && (i != GK_I_SETTINGS || gk.L); }

/* the console, from the name the core passes to gk_init */
typedef struct { const char *name, *tag; uint32_t bg; int pad; } gk_con_t;
static inline const gk_con_t *gk_con(void) {
    static const gk_con_t t[] = {
        {"PlayStation", "PS1", 0xc9cad1u, GKA_PS}, {"Nintendo 64", "N64", 0x26282eu, GKA_N64},
        {"Super Nintendo", "SNES", 0x7b6fc6u, GKA_SNES}, {"NES", "NES", 0xd23a33u, GKA_NES},
        {"Game Boy Advance", "GBA", 0x3b3492u, GKA_GBA}, {"Game Boy", "GB", 0x93a63bu, GKA_GB},
        {"Genesis", "GENESIS", 0x8f1d22u, GKA_GEN}, {"Master System", "SMS", 0x2a2a2du, GKA_MS},
        {"Game Gear", "GG", 0x1d4e89u, GKA_GG}};
    static const gk_con_t none = {"", "", 0x1c1c1fu, GKA_JOY};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; ++i) if (gk.title && !strcmp(gk.title, t[i].name)) return &t[i];
    return &none;
}

/* blending, anti-aliased rounded rectangles, 4 bpp text, A8 icons, ARGB pads (logical coords) */
static inline uint32_t gk_blend(uint32_t a, uint32_t b, unsigned t) {   /* t/255 of a over b */
    uint32_t rb = ((a & 0xff00ffu) * t + (b & 0xff00ffu) * (255 - t)) >> 8 & 0xff00ffu;
    uint32_t g = ((a & 0x00ff00u) * t + (b & 0x00ff00u) * (255 - t)) >> 8 & 0x00ff00u;
    return 0xff000000u | rb | g;
}
static inline void gk_put(uint32_t *fb, int x, int y, uint32_t c, unsigned a) {
    if (!a || (unsigned)x >= (unsigned)gk_w() || (unsigned)y >= (unsigned)gk_h()) return;
    uint32_t *p = gk_at(fb, x, y);
    *p = a >= 255 ? (c | 0xff000000u) : gk_blend(c, *p, a);
}
static inline unsigned gk_cov(int x, int y, int x0, int y0, int x1, int y1, int r) {
    int ccx, ccy;
    if (x < x0 + r) ccx = (x0 + r) * 16; else if (x >= x1 - r) ccx = (x1 - r) * 16; else return 255;
    if (y < y0 + r) ccy = (y0 + r) * 16; else if (y >= y1 - r) ccy = (y1 - r) * 16; else return 255;
    int dx = x * 16 + 8 - ccx, dy = y * 16 + 8 - ccy, R = r * 16;
    int d2 = dx * dx + dy * dy, lo = R < 8 ? 0 : (R - 8) * (R - 8), hi = (R + 8) * (R + 8);
    return d2 <= lo ? 255u : d2 >= hi ? 0u : (unsigned)((hi - d2) * 255 / (hi - lo));
}
static inline void gk_rr(uint32_t *fb, int x0, int y0, int x1, int y1, int r, uint32_t c) {
    if (2 * r > x1 - x0) r = (x1 - x0) / 2;
    if (2 * r > y1 - y0) r = (y1 - y0) / 2;
    gk_fill(fb, x0, y0 + r, x1, y1 - r, c);
    gk_fill(fb, x0 + r, y0, x1 - r, y0 + r, c);
    gk_fill(fb, x0 + r, y1 - r, x1 - r, y1, c);
    for (int y = 0; y < r; ++y) for (int x = 0; x < r; ++x) {
        int xs[2] = {x0 + x, x1 - 1 - x}, ys[2] = {y0 + y, y1 - 1 - y};
        for (int i = 0; i < 2; ++i) for (int j = 0; j < 2; ++j) gk_put(fb, xs[i], ys[j], c, gk_cov(xs[i], ys[j], x0, y0, x1, y1, r));
    }
}
static inline int gk_tw(const gka_font *f, const char *s, int sp) {
    int n = 0;
    for (; *s; ++s) { unsigned ch = (unsigned char)*s; if (ch < 127) n += f->g[ch].adv + sp; }
    return n ? n - sp : 0;
}
static inline int gk_tx(uint32_t *fb, const gka_font *f, int x, int y, const char *s, uint32_t c, int sp) {
    for (; *s; ++s) {
        unsigned ch = (unsigned char)*s;
        if (ch >= 127) continue;
        const gka_glyph *g = &f->g[ch];
        for (int j = 0; j < f->h; ++j)
            for (int i = 0; i < g->w; ++i) {
                unsigned k = (unsigned)(j * g->w + i), v = f->px[g->off + (k >> 1)] >> ((k & 1) * 4) & 15;
                if (v) gk_put(fb, x + i, y + j, c, v * 17);
            }
        x += g->adv + sp;
    }
    return x;
}
/* one line of s cut to width w with "…" (\x05); out holds 64 */
static inline const char *gk_fit(const gka_font *f, const char *s, int w, char *out, const char **rest) {
    int k = 0, brk = -1;
    while (s[k] && k < 63) {
        char t[64]; memcpy(t, s, (size_t)k + 1); t[k + 1] = 0;
        if (gk_tw(f, t, 0) > w) break;
        if (s[k + 1] == ' ' || !s[k + 1]) brk = k + 1;
        ++k;
    }
    int take = !s[k] ? k : rest && brk > 0 ? brk : k;
    memcpy(out, s, (size_t)take); out[take] = 0;
    if (rest) { const char *r = s + take; while (*r == ' ') ++r; *rest = r; }
    else if (s[k]) {   /* cut */
        int m = take;
        for (;;) { memcpy(out + m, "\x05", 2); if (gk_tw(f, out, 0) <= w || !m) break; --m; while (m && out[m - 1] == ' ') --m; }
    }
    return out;
}
static inline void gk_icon(uint32_t *fb, const gka_art *a, int x, int y, uint32_t c) {
    for (int j = 0; j < a->h; ++j) for (int i = 0; i < a->w; ++i) gk_put(fb, x + i, y + j, c, a->a[j * a->w + i]);
}
static inline void gk_padart(uint32_t *fb, const gka_art *a, int x, int y) {   /* premultiplied over */
    for (int j = 0; j < a->h; ++j) for (int i = 0; i < a->w; ++i) {
        uint32_t d = a->rgb[j * a->w + i]; unsigned da = d >> 24;
        if (!da || (unsigned)(x + i) >= (unsigned)gk_w() || (unsigned)(y + j) >= (unsigned)gk_h()) continue;
        uint32_t *p = gk_at(fb, x + i, y + j), q = *p, r = 0xff000000u;
        for (int s = 0; s < 24; s += 8) { unsigned v = (d >> s & 255) + (q >> s & 255) * (255 - da) / 255; r |= (v > 255 ? 255u : v) << s; }
        *p = r;
    }
}

#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_TAPS)
static int gk_emu_tap[2] = {-1, -1};
#endif
/* layout: the sheet, the info block, the pills and the rows, per orientation */
typedef struct { int sx0, sy0, sx1, sy1, ix, iy, iw, px0, px1, ry, gx0, gx1, rows_y, set_y; } gk_lay_t;
static inline int gk_rows(void) { return 3 + (gk.on_debug != 0); }
static inline gk_lay_t gk_layout(void) {
    gk_lay_t l;
    if (gk.portrait) {
        l.sx0 = 8; l.sy0 = 8; l.sx1 = AP_PW - 8; l.sy1 = AP_PH - 8;
        l.ix = 22; l.iy = 22; l.iw = AP_PW - 44;               /* info block on top */
        l.gx0 = 18; l.gx1 = AP_PW - 18; l.rows_y = 136;
        l.set_y = l.rows_y + gk_rows() * GK_ROW_H + 8;
        l.px0 = 18; l.px1 = AP_PW - 18; l.ry = AP_PH - 18 - 36 - 8 - 36;   /* Resume, then Exit below */
    } else {
        l.sx0 = 8; l.sy0 = 8; l.sx1 = AP_W - 8; l.sy1 = AP_H - 8;
        l.ix = 18; l.iy = 18; l.iw = 124;
        l.gx0 = 152; l.gx1 = AP_W - 18; l.rows_y = 18;
        l.set_y = l.rows_y + gk_rows() * GK_ROW_H + 8;
        l.px0 = 18; l.px1 = 142; l.ry = AP_H - 18 - 34 - 8 - 34;
    }
    return l;
}
static inline void gk_item_rect(int i, int *x0, int *y0, int *x1, int *y1) {
    *x0 = *x1 = *y0 = *y1 = -1000;
    if (!gk_item_shown(i)) return;
    gk_lay_t l = gk_layout();
    int ph = gk.portrait ? 36 : 34;
    if (i == GK_I_RESUME || i == GK_I_EXIT) {
        *x0 = l.px0; *x1 = l.px1; *y0 = l.ry + (i == GK_I_EXIT ? ph + 8 : 0); *y1 = *y0 + ph; return;
    }
    if (i == GK_I_SETTINGS) { *x0 = l.gx0; *x1 = l.gx1; *y0 = l.set_y; *y1 = *y0 + GK_ROW_H; return; }
    int r = i == GK_I_SCREEN ? 0 : i == GK_I_TILT ? 1 : i == GK_I_FPS ? 2 : 3;
    *x0 = l.gx0; *x1 = l.gx1; *y0 = l.rows_y + r * GK_ROW_H; *y1 = *y0 + GK_ROW_H;
}
/* the item's hit rectangle (layout coords): bigger than what is drawn and never overlapping.
   Portrait: full width; the rows from just under the info block, the gaps (group / Game
   settings / pills / Resume-Exit) split half and half, Exit to the bottom. Landscape: the left
   column (pills) and the rows meet halfway between them; the first row from the top, the last
   item and Exit to the bottom; Resume from just under the title. */
static inline void gk_item_hit(int i, int *x0, int *y0, int *x1, int *y1) {
    gk_item_rect(i, x0, y0, x1, y1);
    if (*x0 == -1000) return;
    gk_lay_t l = gk_layout();
    int W = gk.portrait ? AP_PW : AP_W, H = gk.portrait ? AP_PH : AP_H;
    int ph = gk.portrait ? 36 : 34, gend = l.rows_y + gk_rows() * GK_ROW_H;
    int last = gk.L ? l.set_y + GK_ROW_H : gend;            /* the bottom of the last row */
    int xm = (l.px1 + l.gx0) / 2;                           /* landscape: column | rows */
    int rows_top = gk.portrait ? l.rows_y - 6 : 0;
    int rows_bot = gk.portrait ? (last + l.ry) / 2 : H;
    if (i == GK_I_RESUME || i == GK_I_EXIT) {
        *x0 = 0; *x1 = gk.portrait ? W : xm;
        int mid = l.ry + ph + 4;
        if (i == GK_I_RESUME) { *y0 = gk.portrait ? rows_bot : l.ry - 6; *y1 = mid; }
        else { *y0 = mid; *y1 = H; }
        return;
    }
    *x0 = gk.portrait ? 0 : xm; *x1 = W;
    if (*y0 == l.rows_y) *y0 = rows_top;                    /* first row */
    if (gk.L && *y1 == gend) *y1 = (gend + l.set_y) / 2;    /* last row of the group, Game settings below */
    if (i == GK_I_SETTINGS) *y0 = (gend + l.set_y) / 2;
    if (*y1 == last) *y1 = rows_bot;                        /* the last row */
}
static inline int gk_item_at(int lx, int ly) {   /* landscape touch -> item, -1 none */
    int x = lx, y = ly;
    if (gk.portrait) { x = AP_PW - 1 - ly; y = lx; }
    for (int i = 0; i < GK_ITEMS; ++i) {
        int x0, y0, x1, y1; gk_item_hit(i, &x0, &y0, &x1, &y1);
        if (x >= x0 && x < x1 && y >= y0 && y < y1) return i;
    }
    return -1;
}
/* Screen orientation's two segments (the same size the Wide | Tall words had): sx the
   control's left, w0 landscape, w1 portrait. Returns the segment under touch (lx, ly), or -1 */
static inline int gk_seg(int lx, int ly, int *sx, int *w0, int *w1) {
    int x0, y0, x1, y1; gk_item_rect(GK_I_SCREEN, &x0, &y0, &x1, &y1);
    *w0 = gk_tw(&GK10B, "Wide", 0) + 16; *w1 = gk_tw(&GK10B, "Tall", 0) + 16;
    *sx = x1 - 10 - *w0 - *w1 - 4;
    int x = lx, y = ly;
    if (gk.portrait) { x = AP_PW - 1 - ly; y = lx; }
    (void)y; (void)y0; (void)y1;
    if (x >= *sx - 6 && x < *sx + 2 + *w0) return 0;       /* the left half reaches a little past the control */
    if (x >= *sx + 2 + *w0) return 1;                       /* the right one out to the row's end */
    return -1;
}
/* a phone outline: landscape (wide) or portrait; 1 px rounded stroke over `bg` */
static inline void gk_phone(uint32_t *fb, int cx, int cy, int tall, uint32_t c, uint32_t bg) {
    int w = tall ? 10 : 16, h = tall ? 16 : 10, x0 = cx - w / 2, y0 = cy - h / 2;
    gk_rr(fb, x0, y0, x0 + w, y0 + h, 3, c);
    gk_rr(fb, x0 + 1, y0 + 1, x0 + w - 1, y0 + h - 1, 2, bg);
    if (tall) gk_fill(fb, cx - 2, y0 + 2, cx + 2, y0 + 3, c);   /* the speaker, at the top */
    else gk_fill(fb, x0 + w - 3, cy - 2, x0 + w - 2, cy + 2, c);
}
/* a grouped row: highlight, divider, icon tile, label */
static inline void gk_row(uint32_t *fb, int i, int hot, const gka_art *ic, uint32_t icol, const char *lab, int first, int last) {
    int x0, y0, x1, y1; gk_item_rect(i, &x0, &y0, &x1, &y1);
    if (i == hot) {
        gk_fill(fb, x0, y0 + (first ? 12 : 0), x1, y1 - (last ? 12 : 0), GK_PRESS);
        if (first) gk_rr(fb, x0, y0, x1, y0 + 24, 12, GK_PRESS);
        if (last) gk_rr(fb, x0, y1 - 24, x1, y1, 12, GK_PRESS);
    }
    if (!first) gk_fill(fb, x0, y0, x1, y0 + 1, GK_DIV);
    int cy = (y0 + y1) / 2;
    gk_rr(fb, x0 + 9, cy - 11, x0 + 31, cy + 11, 6, icol);
    gk_icon(fb, ic, x0 + 20 - ic->w / 2, cy - ic->h / 2, 0xffffffu);
    const char *sp = strchr(lab, '\n');
    if (!sp) { gk_tx(fb, &GK13, x0 + 40, cy - GK13.h / 2, lab, 0xffffffu, 0); return; }
    char a[32]; size_t k = (size_t)(sp - lab) < 31 ? (size_t)(sp - lab) : 31; memcpy(a, lab, k); a[k] = 0;
    gk_tx(fb, &GK13, x0 + 40, cy - GK13.h + 1, a, 0xffffffu, 0);
    gk_tx(fb, &GK13, x0 + 40, cy - 1, sp + 1, 0xffffffu, 0);
}
static inline void gk_toggle(uint32_t *fb, int i, int on) {
    int x0, y0, x1, y1; gk_item_rect(i, &x0, &y0, &x1, &y1);
    int r = x1 - 10, l = r - 34, cy = (y0 + y1) / 2;
    gk_rr(fb, l, cy - 10, r, cy + 10, 10, on ? 0x30d158u : 0x39393du);
    gk_rr(fb, (on ? r - 19 : l + 1), cy - 9, (on ? r - 1 : l + 19), cy + 9, 9, 0xffffffu);
}
static inline void gk_menu_draw(uint32_t *fb, int hot) {
    gk_lay_t l = gk_layout();
    const gk_con_t *c = gk_con();
    gk_rr(fb, l.sx0, l.sy0, l.sx1, l.sy1, 18, GK_BG);
    /* info: tile, caption, title */
    gk_rr(fb, l.ix, l.iy, l.ix + 40, l.iy + 40, 10, c->bg);
    const gka_art *pa = gka_pad[c->pad];
    gk_padart(fb, pa, l.ix + 20 - pa->w / 2, l.iy + 20 - pa->h / 2);
    char cap[32] = "PAUSED";
    if (c->tag[0]) { size_t k = strlen(cap); memcpy(cap + k, " \x01 ", 3); strcpy(cap + k + 3, c->tag); }
    int ty = gk.portrait ? l.iy + 52 : l.iy + 52;
    if (gk.save_note) gk_tx(fb, &GK9B, l.ix, ty, gk.save_note, 0xff6961u, 1);
    else gk_tx(fb, &GK9B, l.ix, ty, cap, GK_GREY, 1);
    const char *name = gk.L && gk.L->title[0] ? gk.L->title : gk.title ? gk.title : "";
    char line[68]; const char *rest = name;
    int maxl = gk.portrait ? 2 : 3;
    for (int n = 0; n < maxl && *rest; ++n) {
        if (n == maxl - 1) gk_fit(&GK15B, rest, l.iw, line, 0), rest = "";
        else gk_fit(&GK15B, rest, l.iw, line, &rest);
        gk_tx(fb, &GK15B, l.ix, ty + 14 + n * 18, line, 0xffffffu, 0);
    }
    /* rows */
    int nr = gk_rows();
    gk_rr(fb, l.gx0, l.rows_y, l.gx1, l.rows_y + nr * GK_ROW_H, 12, GK_GROUP);
    {   /* Screen orientation: [landscape | portrait] phone icons */
        int x0, y0, x1, y1; gk_item_rect(GK_I_SCREEN, &x0, &y0, &x1, &y1);
        int sx, w0, w1; gk_seg(-1, -1, &sx, &w0, &w1);
        /* on one line when it ends 8 px before the control, else "Screen" over "orientation" */
        int one = x0 + 40 + gk_tw(&GK13, "Screen orientation", 0) + 8 <= sx;
        gk_row(fb, GK_I_SCREEN, hot, &gka_ic_screen, 0x0a84ffu, one ? "Screen orientation" : "Screen\norientation", 1, 0);
        int cy = (y0 + y1) / 2;
        gk_rr(fb, sx, cy - 12, x1 - 10, cy + 12, 8, GK_BG);
        int sel = gk.portrait, xx = sx + 2 + (sel ? w0 : 0);
        gk_rr(fb, xx, cy - 10, xx + (sel ? w1 : w0), cy + 10, 6, 0x3a3a3eu);
        gk_phone(fb, sx + 2 + w0 / 2, cy, 0, sel ? GK_GREY : 0xffffffu, sel ? GK_BG : 0x3a3a3eu);
        gk_phone(fb, sx + 2 + w0 + w1 / 2, cy, 1, sel ? 0xffffffu : GK_GREY, sel ? 0x3a3a3eu : GK_BG);
    }
    gk_row(fb, GK_I_TILT, hot, &gka_ic_tilt, 0x5e5ce6u, "Tilt steering", 0, nr == 2);
    gk_toggle(fb, GK_I_TILT, gk.tilt != 0);
    gk_row(fb, GK_I_FPS, hot, &gka_ic_hash, 0x30d158u, "FPS stats", 0, nr == 3);
    gk_toggle(fb, GK_I_FPS, gk.fps);
    if (gk.on_debug) { gk_row(fb, GK_I_DEBUG, hot, &gka_ic_info, GK_GREY, "Debug info", 0, 1); gk_toggle(fb, GK_I_DEBUG, gk.debug); }
    if (gk.L) {
        int x0, y0, x1, y1; gk_item_rect(GK_I_SETTINGS, &x0, &y0, &x1, &y1);
        gk_rr(fb, x0, y0, x1, y1, 12, hot == GK_I_SETTINGS ? GK_PRESS : GK_GROUP);
        gk_row(fb, GK_I_SETTINGS, -1, &gka_ic_gear, 0xff9f0au, "Game settings", 1, 1);
        gk_tx(fb, &GK13, x1 - 18, (y0 + y1) / 2 - GK13.h / 2, "\x03", 0x5a5a5fu, 0);
    }
    /* pills */
    int x0, y0, x1, y1;
    gk_item_rect(GK_I_RESUME, &x0, &y0, &x1, &y1);
    gk_rr(fb, x0, y0, x1, y1, (y1 - y0) / 2, hot == GK_I_RESUME ? 0xd1d1d6u : 0xffffffu);
    {
        int w = gka_ic_play14.w + 7 + gk_tw(&GK13B, "Resume", 0), xx = (x0 + x1 - w) / 2, cy = (y0 + y1) / 2;
        gk_icon(fb, &gka_ic_play14, xx, cy - gka_ic_play14.h / 2, 0x000000u);
        gk_tx(fb, &GK13B, xx + gka_ic_play14.w + 7, cy - GK13B.h / 2, "Resume", 0x000000u, 0);
    }
    gk_item_rect(GK_I_EXIT, &x0, &y0, &x1, &y1);
    gk_rr(fb, x0, y0, x1, y1, (y1 - y0) / 2, hot == GK_I_EXIT ? 0x4a1c1fu : 0x2e1214u);
    gk_tx(fb, &GK13B, (x0 + x1 - gk_tw(&GK13B, "Exit game", 0)) / 2, (y0 + y1) / 2 - GK13B.h / 2, "Exit game", 0xff6961u, 0);
#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_TAPS)
    {   /* NanoEmu: every hit rectangle's outline, and the last tap */
        static const uint32_t hc[GK_ITEMS] = {0xff00ffu, 0x00ffffu, 0xffff00u, 0x00ff00u, 0xff8000u, 0xff0000u, 0x8080ffu};
        for (int i = 0; i < GK_ITEMS; ++i) {
            int a0, b0, a1, b1; gk_item_hit(i, &a0, &b0, &a1, &b1);
            if (a0 == -1000) continue;
            gk_fill(fb, a0 + 1, b0 + 1, a1 - 1, b0 + 2, hc[i]); gk_fill(fb, a0 + 1, b1 - 2, a1 - 1, b1 - 1, hc[i]);
            gk_fill(fb, a0 + 1, b0 + 1, a0 + 2, b1 - 1, hc[i]); gk_fill(fb, a1 - 2, b0 + 1, a1 - 1, b1 - 1, hc[i]);
        }
        if (gk_emu_tap[0] >= 0) gk_rr(fb, gk_emu_tap[0] - 4, gk_emu_tap[1] - 4, gk_emu_tap[0] + 4, gk_emu_tap[1] + 4, 4, 0xff2020u);
    }
#endif
}
/* the game behind the sheet: darkened once per buffer while the menu is up; after a Screen
   switch the old picture no longer fits, so the buffers are cleared instead */
static uint32_t *gk_dimmed[3];
static int gk_dim_clear;
static inline void gk_menu_backdrop(uint32_t *fb) {
    for (int i = 0; i < 3; ++i) if (gk_dimmed[i] == fb) return;
    for (int i = 0; i < 3; ++i) if (!gk_dimmed[i]) { gk_dimmed[i] = fb; break; }
    uint32_t *p = fb, *e = fb + AP_PW * AP_PH;
    if (gk_dim_clear) { while (p < e) *p++ = 0xff050506u; return; }
    for (; p < e; ++p) { uint32_t v = *p; *p = 0xff000000u | ((v >> 2 & 0x3f3f3fu) + (v >> 3 & 0x1f1f1fu)); }
}
static inline int gk_finger(int *x, int *y) {
    const struct nanoos_api *A = gk.A;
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
/* Pauses the game (the app's pause callback silences audio), shows the menu until Resume
 * (GK_RESUME) or Exit game / the Home button (GK_EXIT). The finger that opened it must lift
 * first; a row acts when the finger lifts on it. */
static inline int gk_menu(void) {
    const struct nanoos_api *A = gk.A;
    uint32_t t0 = A->usec();
    if (gk.pause) gk.pause(1);
    if (gk.save) gk.save();
    gk_dimmed[0] = gk_dimmed[1] = gk_dimmed[2] = 0; gk_dim_clear = 0;
    int armed = 0, down = 0, pressed = -1, under = -1, result = -1, dirty = 3, shown_hot = -2, fx = -1, fy = -1;
    uint32_t want = 0;   /* when the pending redraw was asked for */
    while (result < 0) {
        nano_input_t in;
        nano_app_poll_input(&in);
        if (in.home_pressed) { result = GK_EXIT; break; }
        int x = 0, y = 0, t = gk_finger(&x, &y);
#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_TAPS)
        {   /* NanoEmu only (no touch there): a fixed set of taps, 1.8 s apart, each held 0.2 s, in the
               current layout's coords (see gk_emu_taps); the last one lands between Resume and Exit */
            static const short tp[][2] = {{431, 108}, {148, 100}, {300, 90}, {200, 2},   /* landscape */
                                          {140, 154},                                     /* portrait */
                                          {431, 30},                                      /* landscape */
                                          {1, 226}, {60, 131},                            /* portrait */
                                          {70, 183}};                                     /* landscape */
            static uint32_t ts; if (!ts) ts = A->usec();
            uint32_t e = A->usec() - ts, k = e / 1800000u;
            if (k >= 1 && k - 1 < sizeof tp / sizeof tp[0] && e % 1800000u < 200000u) {
                int X = tp[k - 1][0], Y = tp[k - 1][1];
                t = 1; if (gk.portrait) { x = Y; y = AP_PW - 1 - X; } else { x = X; y = Y; }
                gk_emu_tap[0] = X; gk_emu_tap[1] = Y;
            }
        }
#endif
#if defined(NANO_EMU_FILES_ADDR) && defined(GK_EMU_FPS_TOGGLES)
        {   /* NanoEmu only (no touch there): press FPS stats GK_EMU_FPS_TOGGLES times, 0.4 s apart, then Resume */
            static uint32_t tl; static int nt;
            if (!tl) tl = A->usec();
            if (A->usec() - tl > 400000u) {
                tl = A->usec();
                if (nt++ < GK_EMU_FPS_TOGGLES) {
                    gk.fps ^= 1; gk_invalidate(); dirty = 3;
#ifdef GK_EMU_TALL   /* first press: also the Screen row (Tall) and Debug info on */
                    if (nt == 1) { gk.portrait ^= 1; gk_dimmed[0] = gk_dimmed[1] = gk_dimmed[2] = 0; gk_dim_clear = 1;
                                   gk.debug = 1; if (gk.on_debug) gk.on_debug(1); }
#endif
                }
                else result = GK_RESUME;
            }
        }
#endif
        if (!armed) { if (!t) armed = 1; }
        else if (t) {
            under = gk_item_at(x, y); fx = x; fy = y;
            if (!down) { down = 1; pressed = under; }
        } else if (down) {
            down = 0;
            if (pressed >= 0 && pressed == under) {
                if (pressed == GK_I_RESUME) result = GK_RESUME;
                else if (pressed == GK_I_SCREEN) {
                    int sx, w0, w1, sg = gk_seg(fx, fy, &sx, &w0, &w1);   /* a segment: that one; the label: the other */
                    int np = sg >= 0 ? sg : !gk.portrait;
                    if (np != gk.portrait) {
                        gk.portrait = np; gk_invalidate(); dirty = 3;
#ifdef GK_HAVE_TILT
                        tilt_center();   /* a new orientation: its own axis and level */
#endif
                        gk_dimmed[0] = gk_dimmed[1] = gk_dimmed[2] = 0; gk_dim_clear = 1;
                    }
                }
                else if (pressed == GK_I_FPS) { gk.fps ^= 1; gk_invalidate(); dirty = 3; }
                else if (pressed == GK_I_SETTINGS) { gk_arcade_exit(NGAME_EXIT_SETTINGS); result = GK_EXIT; }
                else if (pressed == GK_I_TILT) {
                    gk.tilt = gk.tilt ? 0 : gk.tilt_on; dirty = 3;
#ifdef GK_HAVE_TILT
                    if (gk.tilt) tilt_center();   /* the way the iPod is held now is level */
#endif
                }
                else if (pressed == GK_I_DEBUG) { gk.debug ^= 1; dirty = 3; if (gk.on_debug) gk.on_debug(gk.debug); }
                else result = GK_EXIT;
            }
            pressed = under = -1;
        }
        int hot = down && pressed == under ? pressed : -1;
        if (hot != shown_hot) { shown_hot = hot; dirty = 3; }
        if (!dirty) want = 0;
        else if (!want) want = A->usec() | 1u;
        /* like the games' own loops: wait for the panel at most 100 ms, then draw anyway, so a
           panel that stays busy never leaves a switch unanswered on screen */
        if (dirty && (A->lcd_ready() || A->usec() - want > 100000u)) {
            want = 0;
            uint32_t *fb = A->lcd_back();
            gk_menu_backdrop(fb);
            gk_menu_draw(fb, hot);
            if (A->dcache_clean) A->dcache_clean();
            A->lcd_present();
            --dirty;
        }
        A->lcd_service();
        nano_app_audio_service();
    }
    gk_invalidate();
    if (gk.L) {   /* Arcade keeps what was switched here as this game's settings */
        gk.L->opts[NGAME_OPT_SCREEN] = gk.portrait; gk.L->opts[NGAME_OPT_FPS] = gk.fps;
        gk.L->opts[NGAME_OPT_TILT] = gk.tilt; gk.L->opts[NGAME_OPT_DEBUG] = gk.debug;
    }
#ifdef GK_HAVE_TILT
    if (gk.tilt) tilt_center();   /* resuming: the way the iPod is held now is level */
#endif
    if (gk.pause) gk.pause(0);
    gk.menu_touch = 1;   /* ignore a finger still on the button area */
    gk.paused_us += A->usec() - t0;
    gk_meter.t0 = 0;   /* FPS stats start a fresh second after the menu */
    return result;
}
