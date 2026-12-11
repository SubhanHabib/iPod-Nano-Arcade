#include "lcd.h"
#include "input.h"
#include "devmode.h"
#include "version.h"
#include "timer.h"
#include "trace.h"
#include "drivers.h"
#include "mbx.h"
#include "clk.h"
#include "fmt.h"
#include "touch.h"
#include "btui.h"
#include "mmu.h"
#include "game.h"
#include "report.h"
#include "nand.h"
#include "gameabi.h"
#include "audio.h"

/* Breadcrumbs for the boot app's next launch (report mirrors survive the
 * reset). Appends to the takeover's crumbs; skips mirrors under game chunks. */
static char crumb_buf[1024];
static uint32_t crumb_len, crumb_started;
static int crumb_free(uint32_t base) {
    const volatile uint32_t *h = (const volatile uint32_t *)0x22009000u;
    if (h[0] != 0x4c43374eu || h[1] != 1u || !h[5]) return 1;
    const volatile uint32_t *g = (const volatile uint32_t *)h[5];
    if (g[0] != 0x444c474eu) return 1;
    uint32_t n = g[3] > 64u ? 64u : g[3];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = g[4 + 2 * i], l = g[5 + 2 * i];
        if (l && base < a + l && a < base + RPT_DATA + RPT_MIR_SIZE) return 0;
    }
    return 1;
}
static void crumb(const char *t, uint32_t v) {
    if (!crumb_started) {
        crumb_started = 1;
        uint32_t b = rpt_mirror_find();
        if (b) {
            uint32_t n = ((volatile struct rpt_hdr *)b)->len[RPT_M8_SLOT];
            if (n > 512u) n = 512u;
            for (uint32_t i = 0; i < n; i++) crumb_buf[crumb_len++] = ((volatile char *)(b + RPT_DATA))[i];
        }
    }
    const char *p = "kernel: ";
    while (*p && crumb_len < sizeof crumb_buf - 16u) crumb_buf[crumb_len++] = *p++;
    while (*t && crumb_len < sizeof crumb_buf - 16u) crumb_buf[crumb_len++] = *t++;
    crumb_buf[crumb_len++] = ' ';
    for (int s = 28; s >= 0; s -= 4) crumb_buf[crumb_len++] = "0123456789abcdef"[(v >> s) & 15u];
    crumb_buf[crumb_len++] = '\n';
    uint32_t sum = rpt_sum(crumb_buf, crumb_len);
    for (uint32_t m = 0; m < RPT_MIRRORS; ++m) {
        uint32_t base = rpt_mirror_base[m];
        if (!crumb_free(base)) continue;
        volatile struct rpt_hdr *h = (volatile struct rpt_hdr *)base;
        volatile char *d = (volatile char *)(base + RPT_DATA);
        for (uint32_t i = 0; i < sizeof *h / 4; ++i) ((volatile uint32_t *)h)[i] = 0;
        for (uint32_t i = 0; i < crumb_len; ++i) d[i] = crumb_buf[i];
        h->slot_size = RPT_MIR_SIZE; h->id[RPT_M8_SLOT] = RPT_M8_ID;
        h->len[RPT_M8_SLOT] = crumb_len; h->sum[RPT_M8_SLOT] = sum;
        h->magic[0] = RPT_MAGIC0; h->magic[1] = RPT_MAGIC1;
        h->hdr_sum = rpt_sum(h, __builtin_offsetof(struct rpt_hdr, hdr_sum));
    }
    dcache_clean_all();
}
void reset_stockos(void) __attribute__((noreturn));
#define APPS 6
#define SETTINGS 3   /* Bluetooth Central (btui.c) */
#define DEVMODE 4
#define GAME 5       /* only when NanoOSLoader handed over a game.bin (game.c) */
static const char *const names[APPS] = {"StockOS", "ViceNano", "PS1Emu", "Settings", "DevMode", "Game"};
static const char *const labels[APPS] = {"iP", "VC", "P1", "ST", "DV", "GM"};
static const uint32_t colors[APPS] = {0xff2684ff, 0xffff8800, 0xff28b848, 0xff808080, 0xffa04ce0, 0xffe0306c};
static unsigned apps = APPS - 1;   /* + 1 with a game */
#define BG 0xff1a1a1au
#define GRAY 0xff808080u
/* CPU: PLL-A retuned to a firmware-table rate, buses kept at or under
 * stock; GPU: only the rate field CLKCON+0x1c [29:16] (gates and the
 * memory domain [15:0] kept). Both in clk.c, logged to R86. SAFE's GPU
 * (PLL-A/4) becomes PLL-A 432 / 3 = 144 once the CPU retune applies.
 * chip: the profile's colour on the selector and the launcher's top bar. */
static const struct {
    const char *name;
    uint32_t gpu, chip;
    uint16_t cpu_mhz, gpu_mhz;   /* the targets, shown on the selector */
} profiles[] = {
    {"STOCK", 0x20010000u, 0xff606060u, 342, 133},
    {"432", 0x10030000u, 0xff20a050u, 432, 144},     /* the old SAFE: PLL-A relock */
    {"MAX", 0x20000000u, 0xffd03838u, 532, 266},
    {"GPU", 0x20000000u, 0xff8040c0u, 342, 266},     /* 3: game builds only */
    {"TURBO", 0x20000000u, 0xffe07010u, 684, 266},   /* 4: game builds only */
    {"SAFE", 0x20000000u, 0xff20a050u, 486, 266},    /* 5: game builds only, PLL-C/1 (clk.c) */
};
static unsigned active_profile, selected;
/* Round 10: a scene change draws only into a free back buffer: a queued
 * frame is pushed first (lcd_service, bounded as lcd_flush). The back
 * buffer is never the one being sent (lcd.c), so the timeout fallback
 * only replaces a queued frame. Scene loops draw on lcd_ready() as before. */
static void ready(void) {
    uint32_t t0 = USEC;
    for (uint32_t n = 0; !lcd_ready() && USEC - t0 < 200000u && n < 100000u; ++n) lcd_service();
}
static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) lcd_pixel(x + i, y + j, c);
}
/* font8x8 with k x k pixels per dot, centred on cx */
static void text_k(int cx, int y, const char *s, int k, uint32_t c) {
    int n = 0;
    while (s[n]) ++n;
    for (int x = cx - n * 4 * k; *s; ++s, x += 8 * k)
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 8; ++col)
                if (FONT_GLYPH((unsigned char)*s)[row] >> col & 1) rect(x + col * k, y + row * k, k, k, c);
}
#define BOX 144   /* selector: profile i is x in [i * BOX, (i + 1) * BOX) */
static void clock_selector(unsigned selected) {
    ready();
    lcd_clear(BG);
    lcd_center(16, NANOOS_TITLE, WHITE);
    lcd_center(56, "Choose clock profile", WHITE);
    for (unsigned i = 0; i < 3; ++i) {
        rect((int)i * BOX + 12, 80, BOX - 24, 44, i == selected ? profiles[i].chip : 0xff303030u);
        text_k((int)i * BOX + BOX / 2, 94, profiles[i].name, 2, WHITE);
    }
    fmt_dec(profiles[selected].cpu_mhz); fmt_str(" MHz CPU / ");
    fmt_dec(profiles[selected].gpu_mhz); fmt_str(" MHz GPU");
    fmt_line((LCD_WIDTH - 25 * 8) / 2, 140, WHITE);   /* 25 characters */
    lcd_center(196, "tap or Volume: choose - tap again or Home: start", WHITE);
    lcd_present();
}
static void apply_profile(unsigned selected) {
    clk_apply(selected, profiles[selected].gpu);
    active_profile = selected;
}
/* Launcher: top bar (title, applied clocks, profile chip; a tap on it opens
 * DevMode) over a horizontal carousel of circles. The selected icon is
 * centred and biggest; after a step every icon slides in from where it
 * was (slide decays to 0, one pushed frame at a time). */
#define TOP_H 34
#define CX (LCD_WIDTH / 2)
#define CY 116
#define SPACING 100
static int slide, drawn;   /* drawn: slide * 8 + selected on screen */
/* Partial redraw (round 9): an animation frame (anim set by the caller)
 * redraws only the carousel/name band BAND_Y0..BAND_Y1 (icons y 63..169,
 * name 178..193; full width = the union of old and new extents) into a
 * buffer whose top bar this launcher session drew in full (bars: up to
 * both buffers; the back buffer is two frames old). Any other call (entry
 * from the selector or a scene: profile, DevMode, ViceNano, ... drew
 * since) forgets both and draws the whole screen. */
#define BAND_Y0 60
#define BAND_Y1 196
static int anim;
static uint32_t *bars[2];
static void step(int dir) {
    selected = (selected + apps + dir) % apps;
    slide += dir * SPACING;
}
static void launcher(unsigned selected) {
    static const signed char order[] = {-2, 2, -1, 1, 0};   /* centre on top */
    if (!anim) { ready(); bars[0] = bars[1] = 0; }
    anim = 0;
    uint32_t *b = lcd_back();
    if (b == bars[0] || b == bars[1]) lcd_fill_rows(BAND_Y0, BAND_Y1, BG);
    else {
        bars[bars[0] != 0] = b;
        lcd_clear(BG);
        lcd_text(6, 6, NANOOS_TITLE, WHITE);
        /* applied clocks read back from CLKCON; "*" = PLL unreadable (stock
         * rate shown). A refused CPU retune shows as 342 (R86 says why). */
        int nominal = 0;
        fmt_str("CPU "); fmt_dec(clk_cpu_khz(&nominal) / 1000);
        fmt_str(" MHz  GPU "); fmt_dec(clk_gpu_khz(&nominal) / 1000);
        fmt_str(nominal ? " MHz *" : " MHz");
        fmt_line(6, 20, 0xff60d0ffu);
        rect(LCD_WIDTH - 92, 4, 88, 26, profiles[active_profile].chip);
        text_k(LCD_WIDTH - 48, 9, profiles[active_profile].name, 2, WHITE);
    }
    for (unsigned n = 0; n < 5; ++n) {
        int k = order[n], x = CX + k * SPACING + slide;
        int d = x < CX ? CX - x : x - CX, r = 50 - d * 18 / SPACING;
        unsigned i = (selected + apps + k) % apps;
        if (r < 8) r = 8;
        int s = (unsigned)r / 16;   /* label scale: 3 centred, 2 beside, far ones none */
        if (!k) lcd_circle(x, CY, r + 3, WHITE);
        lcd_circle(x, CY, r, colors[i]);
        text_k(x, CY - 4 * s, labels[i], s, WHITE);
    }
    text_k(CX, 178, names[selected], 2, WHITE);
    drawn = slide * 8 + (int)selected;
    lcd_present();
}
static void placeholder(unsigned target) {
    ready();
    lcd_clear(BG);
    lcd_center(100, names[target], WHITE);
    lcd_center(132, "tap or Home: back", WHITE);
    lcd_present();
}
/* Touch as buttons, one contact at a time: a swipe (SWIPE_PX or more left
 * or right of where it went down) is Vol- / Vol+ as the content follows
 * the finger, sent as soon as a MOVE (or the UP) gets that far, once per
 * contact (touch_x0 -2 = consumed until the UP); an UP short of it is a
 * TAP at touch.x / .y. A DOWN restarts the contact, so a lost UP report
 * costs nothing; an UP with no DOWN or MOVE before it (queued from
 * before) is no tap. */
#define TAP 16u
#define SWIPE_PX 18
static int touch_x0 = -1;   /* -1 no contact, -2 swipe sent */
static unsigned gesture(void) {
    if (!touch_poll()) return 0;
    int up = touch.state >= TOUCH_UP, was = touch_x0;   /* release: 5 and up */
    if (!up && (was == -1 || touch.state == TOUCH_DOWN)) { touch_x0 = touch.x; return 0; }
    if (up) touch_x0 = -1;
    if (was < 0) return 0;
    int dx = touch.x - was;
    unsigned e = dx >= SWIPE_PX ? BUTTON_LEFT : dx <= -SWIPE_PX ? BUTTON_RIGHT : up ? TAP : 0;
    if (e && !up) touch_x0 = -2;
    return e;
}
/* Loading screen (2026-12-10): the launcher's style (dark background, a
 * centred bar; the launcher covers 0..40 %, the kernel 40..100 %), one
 * optional note line (a clock that fell back to STOCK) and one hint line. */
#define LD_BG 0xff101418u
#define LD_TRACK 0xff262d36u
#define LD_FILL 0xff4a90d9u
#define LD_DIM 0xff9090a0u
#define LD_WARN 0xffffc060u
#define LD_W 176
static const char *ld_note;
static char ld_title[32] = "NanoOS";   /* v33: a chained image's title (struct ngame_launch) */
/* v33 Arcade loading screens (portrait; gameabi.h struct ngame_launch): ld_mode 1 loading the
 * front end: its start screen's background and bar (it carries on from 50 %); 2 a core it
 * chained: the front end painted the screen, only the bar at ld_y is ours. The panel buffer
 * is portrait (240 wide), so these write it directly. */
static unsigned ld_mode;
#include "arcade_splash.h"
static void pbar(unsigned y, unsigned pct, uint32_t track, uint32_t fill) {
    uint32_t *b = lcd_back();
    int w = 160 * (int)(pct > 100 ? 100 : pct) / 100;
    if (y > LCD_PANEL_HEIGHT - 5) return;
    for (int r = 0; r < 5; ++r) {
        int in = r == 0 || r == 4;   /* rounded ends */
        uint32_t *p = b + (y + r) * LCD_PANEL_WIDTH;
        for (int x = 40 + in; x < 200 - in; ++x) p[x] = 0xff000000u | (x < 40 + w - in ? fill : track);
    }
}
static void loading(unsigned pct, const char *hint) {
    ready();
    if (ld_mode == 2) {
        pbar(game_launch.ld_y, pct, game_launch.ld_track, game_launch.ld_fill);
        lcd_present();
        return;
    }
    if (ld_mode == 1) {   /* the launcher's picture: Arcade's start screen art (arcade_splash.h) */
        lcd_clear(0xff000000u | SPLASH_BG);
        uint32_t *b = lcd_back() + SPLASH_Y0 * LCD_PANEL_WIDTH, *e = lcd_back() + SPLASH_Y1 * LCD_PANEL_WIDTH;
        for (unsigned i = 0; i < SPLASH_RUNS && b < e; ++i) {
            uint32_t w = splash_runs[i], c = 0xff000000u | (w & 0xffffffu);
            for (unsigned n = (w >> 24) + 1; n-- && b < e;) *b++ = c;
        }
        pbar(SPLASH_BAR_Y, pct / 2, 0x353537u, 0xffffffu);
        lcd_present();
        return;
    }
    lcd_clear(LD_BG);
    text_k(LCD_WIDTH / 2, 70, ld_title, 2, WHITE);
    lcd_center(104, "Loading...", WHITE);
    int x0 = (LCD_WIDTH - LD_W) / 2;
    rect(x0, 124, LD_W, 6, LD_TRACK);
    rect(x0, 124, LD_W * (int)(pct > 100 ? 100 : pct) / 100, 6, LD_FILL);
    if (ld_note) lcd_center(150, ld_note, LD_WARN);
    if (hint) lcd_center(196, hint, LD_DIM);
    lcd_present();
}
#ifdef NANOOS_GAME_PROFILE
/* Game start: TURBO (the build's NANOOS_GAME_PROFILE) starts at once; the
 * loading screen shows "Tap for options" for 1.5 s. A tap there opens the
 * options: STOCK 342 / SAFE 486 / TURBO 684 and "Show debug info". Touch
 * only: no PMU I2C (buttons) traffic before the clock change. SAFE (profile
 * 5) is PLL-C/1 with PLL-A left running (clk.c); the old PLL-A relock SAFE
 * (432) and MAX (532) stalled the game's first NAND read (device,
 * 2026-12-08) and are not offered. SAFE is checked: a NAND read before and
 * after the change must match within a deadline, else STOCK (safe_check). */
#define SPEED_N 3
static const unsigned char speed_ids[SPEED_N] = {0, 5, 4};
#define SPEED_BOX (LCD_WIDTH / SPEED_N)
#define SPEED_Y0 56
#define SPEED_Y1 136
#define DBG_X0 ((LCD_WIDTH - 240) / 2)
#define DBG_Y0 152
#define DBG_Y1 188
static unsigned show_debug;
static void options_screen(unsigned sel, unsigned secs) {
    ready();
    lcd_clear(LD_BG);
    lcd_center(20, "Options", WHITE);
    lcd_center(36, "tap a speed to start", LD_DIM);
    for (unsigned i = 0; i < SPEED_N; ++i) {
        unsigned p = speed_ids[i];
        int x = (int)i * SPEED_BOX;
        rect(x + 6, SPEED_Y0, SPEED_BOX - 12, SPEED_Y1 - SPEED_Y0, i == sel ? profiles[p].chip : 0xff303030u);
        text_k(x + SPEED_BOX / 2, SPEED_Y0 + 16, profiles[p].name, 2, WHITE);
        fmt_dec(profiles[p].cpu_mhz); fmt_str(" MHz");
        fmt_line(x + SPEED_BOX / 2 - 28, SPEED_Y0 + 46, WHITE);   /* 7 characters */
    }
    rect(DBG_X0, DBG_Y0, 240, DBG_Y1 - DBG_Y0, show_debug ? 0xff4a90d9u : 0xff303030u);
    lcd_center(DBG_Y0 + 14, show_debug ? "Show debug info: ON" : "Show debug info: OFF", WHITE);
    fmt_str("STOCK is Apple's own speed. "); fmt_str(profiles[speed_ids[sel]].name);
    fmt_str(" in "); fmt_dec(secs); fmt_str(" s");
    fmt_line(16, 212, LD_DIM);
    lcd_present();
}
/* 1.5 s "Tap for options"; returns the profile to start with */
static unsigned choose_speed(void) {
    unsigned sel = SPEED_N - 1;
    for (unsigned i = 0; i < SPEED_N; ++i) if (speed_ids[i] == NANOOS_GAME_PROFILE) sel = i;
    loading(42, "Tap for options");
    unsigned tapped = 0;
    for (uint32_t t0 = USEC; USEC - t0 < 1500000u && !tapped;) {
        tapped = gesture() != 0;
        lcd_service();
    }
    if (!tapped) { touch_start(); return speed_ids[sel]; }
    crumb("options opened", 0);
    /* the options: 20 s without a touch starts the highlighted speed */
    uint32_t t0 = USEC;
    unsigned shown = ~0u;
    for (;;) {
        uint32_t el = USEC - t0;
        if (el >= 20000000u) break;
        unsigned secs = 20u - el / 1000000u;
        if (secs != shown) { options_screen(sel, secs); shown = secs; }
        unsigned g = gesture();
        lcd_service();
        if (!g) continue;
        t0 = USEC; shown = ~0u;
        if (g != TAP) { sel = (sel + (g & BUTTON_RIGHT ? 1u : SPEED_N - 1u)) % SPEED_N; continue; }
        if (touch.y >= SPEED_Y0 - 10 && touch.y < SPEED_Y1 + 10) {
            unsigned i = (unsigned)touch.x / SPEED_BOX;
            sel = i >= SPEED_N ? SPEED_N - 1 : i;
            break;
        }
        if (touch.y >= DBG_Y0 - 8 && touch.y < DBG_Y1 + 8) show_debug ^= 1u;
    }
    loading(45, 0);
    lcd_flush();
    /* let the panel go quiet after the tap, then drop what it queued */
    for (uint32_t t1 = USEC; USEC - t1 < 500000u;) lcd_service();
    touch_start();
    return speed_ids[sel];
}
/* SAFE's NAND check. Before the clock change: find a row that reads (the
 * diagnostic page read, then the game's DMA "direct" read of the same row),
 * keep return codes, checksums and time. After it: the same reads must give
 * the same codes and checksums, within max(250 ms, 4 x the stock time).
 * Every FMC wait in nand.c is bounded (20 ms), so a slow or failing
 * controller ends as a code here; only a bus access that never completes
 * (an unclocked FMC) could still hang the CPU. */
static uint32_t chk_buf[4096 + 64] __attribute__((aligned(32), section(".bss.dma")));
static uint32_t chk_meta[16] __attribute__((section(".bss.dma")));
static struct { uint32_t row, us[2], sum[2][2]; int rc[2][2], code; } chk;
static void chk_read(unsigned k) {
    nand_passive = 1;
    uint32_t t0 = USEC;
    int r = nand_inspect_ppn_page(0, chk.row, chk_buf, chk_meta);
    chk.rc[k][0] = r;
    chk.sum[k][0] = r == 0 || r == -2 ? rpt_sum(chk_buf, 16384u) ^ rpt_sum(chk_meta, sizeof chk_meta) : 0;
    nand_passive = 1;
    r = nand_read_ppn_direct(0, chk.row, 1, chk_buf, chk_meta);
    chk.rc[k][1] = r;
    chk.sum[k][1] = r == 0 ? rpt_sum(chk_buf, 4096u) : 0;
    chk.us[k] = USEC - t0;
}
/* 1 = a row was found that reads at stock (else the check is skipped) */
static int safe_check_prepare(void) {
    static const uint32_t rows[] = {0, 128, 256, 1024, 2048, 4096, 8192, 16384};
    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        chk.row = rows[i];
        chk_read(0);
        if (chk.rc[0][0] == 0) return 1;
    }
    return 0;
}
/* 0 = passed; else 1 time, 2 page read differs, 3 direct read differs */
static int safe_check(void) {
    chk_read(1);
    uint32_t lim = chk.us[0] * 4u > 250000u ? chk.us[0] * 4u : 250000u;
    if (chk.us[1] > lim) return 1;
    if (chk.rc[1][0] != chk.rc[0][0] || chk.sum[1][0] != chk.sum[0][0]) return 2;
    if (chk.rc[1][1] != chk.rc[0][1] || chk.sum[1][1] != chk.sum[0][1]) return 3;
    return 0;
}
#endif
/* Debug info (the old stage screens' details), on request or after an
 * error. wait_us 0: until a tap (at most 15 s). */
static uint32_t boot_t0;
static int boot_clk = 0x7fffffff;   /* clk_apply result; not run yet */
static int boot_game = -1;          /* game_boot result; not run yet */
static void debug_screen(const char *title, const char *foot) {
    extern unsigned game_why, game_map_updates, game_map_runs, game_mount_line;
    extern int game_handoff_rc;
    int nominal = 0;
    ready();
    lcd_clear(LD_BG);
    lcd_center(8, title, WHITE);
    int y = 30;
    fmt_str(NANOOS_TITLE); fmt_line(8, y, LD_DIM); y += 14;
    fmt_str("game_boot "); fmt_str(boot_game < 0 ? "not run" : boot_game ? "ok" : "FAILED");
    if (game_why) { fmt_str(", game.c line "); fmt_dec(game_why); }
    fmt_line(8, y, WHITE); y += 14;
    fmt_str("map upd "); fmt_dec(game_map_updates); fmt_str(" runs "); fmt_dec(game_map_runs);
    fmt_str(" mount line "); fmt_dec(game_mount_line); fmt_str(" handoff "); fmt_sdec(game_handoff_rc);
    fmt_line(8, y, WHITE); y += 14;
    fmt_str("clock "); fmt_str(profiles[active_profile].name);
    if (boot_clk != 0x7fffffff) { fmt_str(" R86 result "); fmt_sdec(boot_clk); }
    fmt_line(8, y, WHITE); y += 14;
    fmt_str("CPU "); fmt_dec(clk_cpu_khz(&nominal) / 1000);
    fmt_str(" MHz  GPU "); fmt_dec(clk_gpu_khz(&nominal) / 1000);
    fmt_str(nominal ? " MHz (nominal)" : " MHz");
    fmt_line(8, y, WHITE); y += 14;
#ifdef NANOOS_GAME_PROFILE
    if (chk.code) {
        fmt_str("SAFE check "); fmt_sdec(chk.code); fmt_str(" row "); fmt_dec(chk.row);
        fmt_str(" rc "); fmt_sdec(chk.rc[0][0]); fmt_str("/"); fmt_sdec(chk.rc[0][1]);
        fmt_str(" -> "); fmt_sdec(chk.rc[1][0]); fmt_str("/"); fmt_sdec(chk.rc[1][1]);
        fmt_line(8, y, WHITE); y += 14;
        fmt_str("SAFE check us "); fmt_dec(chk.us[0]); fmt_str(" -> "); fmt_dec(chk.us[1]);
        fmt_line(8, y, WHITE); y += 14;
    }
#endif
    fmt_str("NAND errors "); fmt_dec(nand.errors); fmt_str(" first phase "); fmt_hex(nand.ph, 6);
    fmt_line(8, y, WHITE); y += 14;
    fmt_str("since kernel start "); fmt_dec((USEC - boot_t0) / 1000); fmt_str(" ms");
    fmt_line(8, y, WHITE); y += 14;
    if (ld_note) { lcd_center(y + 6, ld_note, LD_WARN); }
    lcd_center(222, foot, LD_DIM);
    lcd_flush();
}
static void __attribute__((unused)) debug_wait(void) {
    touch_start();
    for (uint32_t t0 = USEC; USEC - t0 < 15000000u;) {
        unsigned g = gesture();
        lcd_service();
        if (g == TAP) break;
    }
    touch_start();
}
#ifdef NANOOS_GAME_PROFILE
#ifndef NANOOS_GAME_GPU
#define NANOOS_GAME_GPU 0x20010000u   /* PLL-B/2 = 133 MHz: the STOCK selector's GPU rate */
#endif
/* Optional clock profile for a loader-requested game image (0 STOCK, 5 SAFE, 4 TURBO), from
 * STOCK. clk_apply logs before/after to R86 and rolls back to stock if any step fails to read
 * back. dbg: the debug screen (tap to continue) before the game; a speed note shows only
 * with it in a chained launch (quiet: Arcade's Debug info setting). */
static void start_clock(unsigned chosen, unsigned dbg) {
    /* SAFE: NAND reference read at stock first (skipped if no row reads) */
    int check = chosen == 5 && safe_check_prepare();
    ld_note = 0; chk.code = 0;
    boot_clk = clk_apply(chosen, NANOOS_GAME_GPU);
    active_profile = chosen;
    if (chosen && boot_clk <= 0) {
        /* refused or rolled back by clk.c: running at stock (R86 says why) */
        active_profile = 0;
        ld_note = chosen == 5 ? "SAFE not available here: running at STOCK"
                              : "Speed change failed: running at STOCK";
    } else if (check && (chk.code = safe_check()) != 0) {
        boot_clk = clk_fallback(chosen, -100 - chk.code);
        active_profile = 0;
        ld_note = "SAFE failed a disk check: running at STOCK";
    }
    crumb("clock result", (uint32_t)boot_clk);
    if (ld_note) crumb(ld_note, (uint32_t)chk.code);
    if ((ld_note && !game_launch.from) || dbg) {
        debug_screen(ld_note ? "Speed note (tap to continue)" : "Debug info (tap to continue)",
                     "tap to start the game");
        debug_wait();
        ld_mode = 0;   /* the debug screen replaced a painted loading screen */
    }
    loading(100, 0);
    lcd_flush();
}
#endif
/* After an image returns: keep its exit report in every mirror; the red "Game ended" screen
 * only for a failed run (a chained run: only with Debug info on). */
static void after_game(int quiet) {
        /* keep the game's own exit report (it rewrites the mirrors): only crumb if it left none */
        uint32_t gb = rpt_mirror_find();
        /* games write live reports only to the high mirrors (4, 5: outside
         * their heap); the game is done now, so copy it to every mirror in
         * case the high ones do not survive the restart */
        if (gb) {
            static char rep[RPT_MIR_SIZE];
            volatile struct rpt_hdr *gh = (volatile struct rpt_hdr *)gb;
            uint32_t n = gh->len[RPT_M8_SLOT], sum = gh->sum[RPT_M8_SLOT];
            for (uint32_t i = 0; i < n; ++i) rep[i] = ((volatile char *)(gb + RPT_DATA))[i];
            rpt_mirror_write(rep, n, sum);
            gb = rpt_mirror_find();
            /* show how the game ended (its last report lines) before the restart,
             * only when it failed: a normal quit goes straight back */
            int failed = 0;
            for (uint32_t i = 0; i + 4 <= n && !failed; ++i)
                failed = rep[i] == 'F' && rep[i + 1] == 'A' && rep[i + 2] == 'I' && rep[i + 3] == 'L';
            if (failed && !quiet) {
            lcd_clear(0xff400000u);
            lcd_center(8, "Game ended. Last log lines:", WHITE);
            uint32_t e = n, lines = 0, s0 = n;
            while (s0 > 0 && lines < 13) { --s0; if (rep[s0] == '\n' && s0 + 1 < e) ++lines; }
            int y = 30;
            for (uint32_t a = s0; a < e && y < 214;) {
                char ln[54]; uint32_t k = 0;
                while (a < e && rep[a] != '\n') { if (k < 53) ln[k++] = rep[a] >= 32 && rep[a] < 127 ? rep[a] : '?'; ++a; }
                ++a; ln[k] = 0;
                if (k) { lcd_center(y, ln, WHITE); y += 14; }
            }
            lcd_center(222, game_launch.back[0] ? "Returning in 20 s" : "Restarting in 20 s", 0xffc0c0c0u);
            lcd_flush();
            for (uint32_t t0 = USEC; USEC - t0 < 20000000u;) lcd_service();
            }
        }
        if (!gb || ((volatile struct rpt_hdr *)gb)->sum[RPT_M8_SLOT] == rpt_sum(crumb_buf, crumb_len)) crumb("game_run returned", 0);
}
/* v33 (gameabi.h struct ngame_launch): run what the image that returned asked for: next
 * (a core, at the requested clock), else back (the front end, at STOCK). Returns when
 * neither is set: the caller resets to StockOS as before. */
static void chain(void) {
    struct ngame_launch *L = &game_launch;
    for (;;) {
        char path[NGAME_LAUNCH_PATH];
        unsigned to_front = 0;
        char *src = L->next;
        if (!src[0]) { src = L->back; to_front = 1; }
        if (!src[0]) return;
        unsigned k = 0;
        for (; k + 1 < sizeof path && src[k]; ++k) path[k] = src[k];
        path[k] = 0;
        src[0] = 0;
        audio_stop();
#ifdef NANOOS_GAME_PROFILE
        if (active_profile) { boot_clk = clk_stock(); active_profile = 0; }
#endif
        if (to_front) { static const char t[] = "Arcade"; for (k = 0; k < sizeof t; ++k) ld_title[k] = t[k]; }
        else {
            for (k = 0; k + 1 < sizeof ld_title && L->title[k]; ++k) ld_title[k] = L->title[k];
            ld_title[k] = 0;
            if (!k) { static const char t[] = "NanoOS"; for (k = 0; k < sizeof t; ++k) ld_title[k] = t[k]; }
        }
        ld_note = 0;
        ld_mode = to_front ? 1u : L->ld_y ? 2u : 0u;
        loading(30, 0);
        lcd_flush();
        crumb(to_front ? "chain: back" : "chain: next", L->seq);
        int ok = game_load_path(path);
        boot_game = ok;
        if (!ok) {
            extern unsigned game_why;
            crumb("chain: load failed, line", game_why);
            if (!to_front && L->back[0]) { L->exit = NGAME_EXIT_NOLOAD; L->status = game_why; continue; }
            /* v14b: nothing left to go back to: straight to StockOS, the 20 s screen only
             * with Debug info on (the launch's option or the kernel debug flag) */
            if ((L->kflags & NGAME_KF_DEBUG) || L->opts[NGAME_OPT_DEBUG]) {
                char msg[40] = "no game: game.c line 0000";
                unsigned v = game_why;
                for (int i = 24; i >= 21; --i) { msg[i] = (char)('0' + v % 10); v /= 10; }
                ld_note = msg; ld_mode = 0;
                debug_screen("Could not load the game", "Restarting in 20 s");
                for (uint32_t t0 = USEC; USEC - t0 < 20000000u;) lcd_service();
            }
            return;
        }
        loading(75, 0);
        L->from = !to_front;
        L->seq++;
        if (!to_front) { L->exit = 0; L->status = 0; }
        touch_start();
#ifdef NANOOS_GAME_PROFILE
        start_clock(to_front ? 0u : L->profile == 4 || L->profile == 5 ? L->profile : 0u,
                    !to_front && (L->kflags & NGAME_KF_DEBUG));
#else
        loading(100, 0);
        lcd_flush();
#endif
        L->ld_y = 0;   /* painted for this launch only */
        crumb("game_run start", 0); game_run();
        after_game(!(L->kflags & NGAME_KF_DEBUG));
    }
}
void kernel_main(void) {
    boot_t0 = USEC;
    unsigned scene = 0, profile = 0;
    unsigned choosing_clock = 1;
    unsigned drivers_page = 0;     /* DevMode: 0 stats, 1 drivers, 2 GPU */
    /* first: the game chunks in high DRAM are only intact until NanoOS
     * writes there (memmap.h) */
    crumb("entered, MMU off", 0);
    game_launch.magic = NGAME_LAUNCH_MAGIC; game_launch.size = sizeof game_launch;
    mmu_init();
    crumb("mmu_init done", 0);
    lcd_init();           /* LCD buffers 0x08200000.. do not touch the staged game */
    crumb("lcd_init done", 0);
    input_init();
    crumb("input_init done", 0);
#ifdef NANOOS_GAME_PROFILE
    /* v33: a front end (Arcade) runs at STOCK without the picker; its cores get the speed */
    int front = game_staged_frontend();
    if (front) ld_mode = 1;
#endif
    loading(40, 0);
    lcd_flush();
    crumb("loading screen shown", 0);
#ifdef NANOOS_GAME_PROFILE
    /* choose before loading: after game_boot the flow below is the pre-picker one */
    touch_start();
    if (front) { static const char t[] = "Arcade"; for (unsigned k = 0; k < sizeof t; ++k) ld_title[k] = t[k]; loading(45, 0); }
    unsigned chosen = front ? 0u : choose_speed();
    crumb("speed chosen", chosen);
    loading(50, 0);
#endif
    int game_ready = game_boot();
    boot_game = game_ready;
    apps += game_ready;
    { extern unsigned game_why; crumb(game_ready ? "game_boot ok" : "game_boot failed, line", game_ready ? 0 : game_why); }
    if (game_ready) loading(75, 0);
    touch_start();
    /* A valid separate game image is an explicit loader request. Run it
     * instead of the lab suite, then return through the normal chainloader
     * reset. Without a game image, preserve unattended hardware validation. */
#ifdef NANOOS_GAME_PROFILE
    /* Optional clock profile for a loader-requested game image (0 STOCK,
     * 1 SAFE, 2 MAX). clk_apply logs before/after to R86 and rolls back to
     * stock if any step fails to read back. */
#ifndef NANOOS_GAME_GPU
#define NANOOS_GAME_GPU 0x20010000u   /* PLL-B/2 = 133 MHz: the STOCK selector's GPU rate */
#endif
    if (game_ready) start_clock(chosen, show_debug);
#endif
    if (!game_ready) {   /* show why instead of an instant reset (looks like a crash) */
        extern unsigned game_why;
        char msg[40] = "no game: game.c line 0000";
        unsigned v = game_why;
        for (int i = 24; i >= 21; --i) { msg[i] = (char)('0' + v % 10); v /= 10; }
        ld_note = msg;
        debug_screen("Could not load the game", "Restarting in 20 s");
        for (uint32_t t0 = USEC; USEC - t0 < 20000000u;) lcd_service();
        reset_stockos();
    }
    if (game_ready) {
        game_launch.seq = 1;
        crumb("game_run start", 0); game_run();
        after_game(game_launch.back[0] || game_launch.next[0] ? !(game_launch.kflags & NGAME_KF_DEBUG) : 0);
        chain();
        reset_stockos();
    }
    mbx_autorun();
    reset_stockos();
    clock_selector(profile);
    for (;;) {
        /* Input every pass: lcd_service() only does a bounded slice of a
         * frame (a copy chunk or one DSI condition), so a short Home press
         * is not lost behind a frame push. */
        trace(8);
        /* touch first, before the PMU I2C poll that can block for ms.
         * Everywhere but ViceNano (it reads touch itself: drag = camera,
         * the gesture is dropped, so no touch queued in a game comes out as
         * a tap on the launcher); in a scene a tap goes back like Home:
         * anywhere on a placeholder, on DevMode's title strip (a swipe
         * pages DevMode like the volume keys) */
        touch_fast = scene != 1;    /* round 12: ViceNano keeps the 1-in-16 cadence */
        unsigned tap = gesture();
        unsigned keys = input_poll();
        lcd_service();
        devmode_tick();
        if (scene == 1) tap = 0;
        if (tap != TAP) keys |= tap, tap = 0;
        if (tap && scene && (scene < SETTINGS || touch.y < TOP_H)) keys |= BUTTON_HOME;
        if (scene == SETTINGS) keys = btui_tick(keys, tap);
        /* leaving the GPU test: no stalled MBX work left (full launcher redraw follows) */
        if ((keys & BUTTON_HOME) && drivers_page == 2) mbx_test_leave();
        if (choosing_clock) {
            unsigned old = profile;
            if (keys & BUTTON_LEFT) profile = (profile + 2) % 3;
            if (keys & BUTTON_RIGHT) profile = (profile + 1) % 3;
            /* tap a profile to choose it, the chosen one again to confirm */
            if (tap && touch.y >= 70 && touch.y < 134) {
                unsigned i = (unsigned)touch.x / BOX;
                if (i == profile) keys |= BUTTON_HOME;
                profile = i;
            }
            if (keys & BUTTON_HOME) {
                apply_profile(profile);
                choosing_clock = 0;
                launcher(selected);
            } else if (profile != old) clock_selector(profile);
        } else if (scene) {
            if (keys & BUTTON_HOME) { scene = 0; drivers_page = 0; launcher(selected); }
            else if (scene == DEVMODE) {
                /* Vol+ opens the Drivers page (probes run on entry),
                 * Vol+ again the MBX GPU test, Vol- goes back to the stats;
                 * on the GPU test Vol+/Vol- select the variant */
                if (drivers_page == 2) mbx_test_key(keys);   /* GPU: variant */
                else {
                    if (keys & BUTTON_RIGHT) {
                        if (++drivers_page == 1) drivers_enter(); else mbx_test_enter();
                    }
                    if (keys & BUTTON_LEFT) drivers_page = 0;
                }
                if (drivers_page == 1) drivers_service();
                /* live screen: draw the next frame once the last one is
                 * queued no more (it is drawn while that one is pushed) */
                if (lcd_ready()) {
                    if (drivers_page == 2) mbx_test_draw();
                    else if (drivers_page) drivers_draw(); else devmode_draw();
                }
            }
        } else {
            if (keys & BUTTON_LEFT) step(-1);
            if (keys & BUTTON_RIGHT) step(1);
            /* top bar: DevMode; the centre icon: open; a side one:
             * bring it to the centre */
            if (tap && touch.y < TOP_H) { selected = DEVMODE; keys |= BUTTON_HOME; }
            else if (tap && touch.y < CY + 80) {
                int k = (touch.x + 2 * SPACING + SPACING / 2 - CX) / SPACING - 2;
                if (k) step(k); else keys |= BUTTON_HOME;
            }
            if (keys & BUTTON_HOME) {
                slide = 0;
                if (!selected) reset_stockos();
                scene = selected;
                if (scene == DEVMODE) { devmode_enter(); if (lcd_ready()) devmode_draw(); }
                else if (scene == SETTINGS) btui_enter();
                else if (scene == GAME) { touch_fast = 0; game_run(); scene = 0; launcher(selected); }
                else placeholder(scene);
            } else if (lcd_ready()) {
                /* one animation step per pushed frame */
                slide = slide * 2 / 3;
                if (slide < 4 && slide > -4) slide = 0;
                if (slide * 8 + (int)selected != drawn) { anim = 1; launcher(selected); }
            }
        }
    }
}
