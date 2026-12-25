/* GBA (gpSP) on NanoOS: a cartridge picker, then the game at 1.5x in landscape
 * with touch controls drawn over it. Home quits back to NanoOS. Read-only: the
 * cartridge's save lives in RAM for this session. A report goes to the RAM
 * mirrors (exported to /Apps/Data/NanoOS/report.txt by the next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "gba_core.h"
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */
#include "saves.h"

static const struct nanoos_api *A;

/* ---------- report ---------- */
static char report[8192];
static unsigned used;
static void text(const char *s) { while (*s && used + 1 < sizeof report) report[used++] = *s++; }
static void word(uint32_t x) {
    if (used + 10 >= sizeof report) return;
    for (unsigned i = 0; i < 8; ++i) report[used++] = "0123456789abcdef"[(x >> (28 - i * 4)) & 15u];
    report[used++] = ' ';
}
static void publish(void) { report[used] = 0; rpt_mirror_write_live(report, used, rpt_sum(report, used)); if (A->dcache_clean) A->dcache_clean(); }

/* ---------- cartridge ---------- */
static nano_file_t *cart;
int gba_host_cart_read(size_t offset, void *dest, size_t length) {
    uint8_t *d = dest;
    while (length) {
        uint32_t n = length > 0x40000u ? 0x40000u : (uint32_t)length;
        int got = nano_fs_pread(cart, offset, d, n);
        if (got <= 0) return 0;
        d += got; offset += (uint32_t)got; length -= (uint32_t)got;
    }
    return 1;
}
static unsigned rom_pages;
extern uint32_t skip_next_frame;   /* gpSP: skip rendering the next frame */
void *nano_gpsp_alloc(size_t bytes) { void *p = malloc(bytes); if (p && bytes == (1u << 20)) ++rom_pages; return p; }
void nano_gpsp_free(void *p) { free(p); }

/* ---------- screen (kernel landscape 432x240: fb[x * 240 + 239 - y]) ---------- */
static void wait_ready(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
}
static void present(void) { if (A->dcache_clean) A->dcache_clean(); A->lcd_present(); A->lcd_service(); }

#define OX 36   /* 360x240 picture centred on 432 */
static uint16_t col_src[360];
static uint16_t row_src[240];
static void blit(uint32_t *fb, const uint16_t *src) {
    for (unsigned ox = 0; ox < 360; ++ox) {
        uint32_t *out = fb + (OX + ox) * 240 + 239;   /* y = 0 */
        const uint16_t *s = src + col_src[ox];
        for (unsigned oy = 0; oy < 240; ++oy) {
            uint32_t p = s[row_src[oy] * 240u];
            uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
            *out-- = 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
        }
    }
}
static void put(uint32_t *fb, int x, int y, uint32_t c) { if ((unsigned)x < 432u && (unsigned)y < 240u) fb[x * 240 + 239 - y] = c; }
static void ring(uint32_t *fb, int cx, int cy, int r, uint32_t c) {
    for (int a = -r; a <= r; ++a) {
        int b = 0; while ((b + 1) * (b + 1) + a * a <= r * r) ++b;
        put(fb, cx + a, cy + b, c); put(fb, cx + a, cy - b, c); put(fb, cx + b, cy + a, c); put(fb, cx - b, cy + a, c);
    }
}
static void box(uint32_t *fb, int x0, int y0, int x1, int y1, uint32_t c) {
    for (int x = x0; x <= x1; ++x) { put(fb, x, y0, c); put(fb, x, y1, c); }
    for (int y = y0; y <= y1; ++y) { put(fb, x0, y, c); put(fb, x1, y, c); }
}

/* ---------- controls: the Arcade app's Game Boy Advance layout (gk.land) and the portrait one ---------- */
static unsigned held;
static void draw_controls(uint32_t *fb) { gk_controls(fb, held, 0); }
static void pads_init(void) {
    ap_layout_gba(&gk.land, GBA_UP, GBA_DOWN, GBA_LEFT, GBA_RIGHT, GBA_A, GBA_B, GBA_L, GBA_R, GBA_SELECT, GBA_START);
    ap_layout_gba_portrait(&gk.port, GBA_UP, GBA_DOWN, GBA_LEFT, GBA_RIGHT, GBA_A, GBA_B, GBA_L, GBA_R, GBA_SELECT, GBA_START);
    gk_set_portrait_picture(0, 160);   /* 240x160 1:1 at the top */
}
static unsigned touch_keys(int *n_out, int *menu) {
    held = gk_touch(n_out, menu);
    return held;
}

/* ---------- audio: stereo ring at the core's rate ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static uint32_t wpos, audio_rate, audio_ok, audio_resyncs;
static void audio_push(const int16_t *s, unsigned frames, unsigned rate) {
    if (!audio_ok) {
        if (!rate) return;
        memset(ring_buf, 0, sizeof ring_buf);
        audio_rate = rate;
        audio_ok = nano_app_audio_start(ring_buf, RING, rate, 1) ? 1u : 2u;
        wpos = nano_app_audio_position() + rate / 15u;   /* ~66 ms ahead */
    }
    if (audio_ok != 1u) return;
    uint32_t play = nano_app_audio_position();
    uint32_t ahead = (wpos - play) % RING;
    if (ahead < rate / 60u || ahead > RING / 2u) { wpos = play + rate / 15u; ++audio_resyncs; }
    for (unsigned i = 0; i < frames; ++i) {
        uint32_t w = (wpos + i) % RING;
        ring_buf[w * 2] = s[i * 2]; ring_buf[w * 2 + 1] = s[i * 2 + 1];
    }
    wpos += frames;
    nano_app_audio_service();
}
/* game kit menu: silence the ring while paused, then write ahead of the player again */
static void audio_pause(int paused) {
    if (audio_ok != 1u) return;
    if (paused) memset(ring_buf, 0, sizeof ring_buf);
    else wpos = nano_app_audio_position() + audio_rate / 15u;
    if (A->dcache_clean) A->dcache_clean();
}

/* ---------- picker ---------- */
static const char *slots[] = {   /* [0] becomes Arcade's path when Arcade starts the game */
    "/Data/Advance/Games/00/cart.bin", "/Data/Advance/Games/01/cart.bin", "/Data/Advance/Games/02/cart.bin",
    "/Data/Advance/Games/03/cart.bin", "/Data/Advance/Games/04/cart.bin", "/Data/Advance/Games/05/cart.bin",
    "/Data/Advance/Games/06/cart.bin", "/Data/Advance/Games/07/cart.bin", "/Data/Advance/Game.gba",
    "/Apps/Data/GBA/game.gba",
};
#define NSLOTS (sizeof slots / sizeof slots[0])
static char titles[NSLOTS][48];
static uint32_t sizes[NSLOTS];
static void hx(char *o, uint32_t v) { for (int i = 7; i >= 0; --i) { o[i] = "0123456789abcdef"[v & 15]; v >>= 4; } o[8] = 0; }
static void cat(char *o, const char *s) { while (*o) ++o; while ((*o++ = *s++)) ; }
static int pick(void) {
    static char size_txt[NSLOTS][40];
    const char *names[NSLOTS], *details[NSLOTS];
    if (gk_arcade()) {   /* Arcade chose the game: open exactly that file, no list */
        nano_file_t *f = nano_fs_open(gk_arcade());
        if (!f) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; }
        slots[0] = gk_arcade();
        sizes[0] = (uint32_t)nano_fs_size(f);
        nano_fs_close(f);
        { unsigned k = 0; for (; gk.L->title[k] && k < sizeof gk.L->title && k + 1 < sizeof titles[0]; ++k) titles[0][k] = gk.L->title[k]; titles[0][k] = 0; }
        return 0;
    }
    int count = 0, idx[NSLOTS];
    for (unsigned i = 0; i < NSLOTS; ++i) {
        nano_file_t *f = nano_fs_open(slots[i]);
        if (!f) continue;
        sizes[i] = (uint32_t)nano_fs_size(f);
        if (i >= 8 || !ui_library_name("/Data/Advance/library.txt", (int)i, titles[i], sizeof titles[i])) {
            char t[13] = {0};
            int got = nano_fs_pread(f, 0xa0, t, 12);
            if (got != 12) {
                uint32_t e[8]; char h[9]; nano_fs_lasterr(e);
                titles[i][0] = '?'; titles[i][1] = 0;
                hx(h, (uint32_t)got); cat(titles[i], h + 6); cat(titles[i], " ");
                for (unsigned q = 0; q < 4; ++q) { hx(h, e[q]); cat(titles[i], h); cat(titles[i], " "); }
                size_txt[i][0] = 0;
                for (unsigned q = 4; q < 8; ++q) { hx(h, e[q]); cat(size_txt[i], h); cat(size_txt[i], " "); }
            }
            if (got == 12) {
                unsigned k = 0;
                for (; k < 12 && t[k] >= 32 && t[k] < 127; ++k) titles[i][k] = t[k];
                titles[i][k] = 0;
                if (!k) {
                    uint32_t e[8], w; char h[9]; nano_fs_lasterr(e);
                    titles[i][0] = '?'; titles[i][1] = 'd'; titles[i][2] = ' '; titles[i][3] = 0;
                    for (unsigned q = 0; q < 3; ++q) { memcpy(&w, t + q * 4, 4); hx(h, w); cat(titles[i], h); cat(titles[i], " "); }
                    size_txt[i][0] = 0;
                    for (unsigned q = 0; q < 4; ++q) { hx(h, e[q]); cat(size_txt[i], h); cat(size_txt[i], " "); }
                }
            }
        }
        if (!titles[i][0]) { titles[i][0] = '?'; titles[i][1] = 0; }
        nano_fs_close(f);
        if (titles[i][0] != '?' || !titles[i][1]) ui_size_text(sizes[i], size_txt[i]);
        names[count] = titles[i]; details[count] = size_txt[i];
        idx[count++] = (int)i;
    }
    if (!count) return -1;
    int r = ui_menu("Game Boy Advance", names, details, count);
    if (r < 0) return -2;
    ui_message("Game Boy Advance", titles[idx[r]], "Loading...");
    return idx[r];
}

/* ---------- main ---------- */
/* the cartridge's SRAM, flash or EEPROM */
static uint8_t *save_region(uint32_t loaded, uint32_t *size) { return gba_core_save(loaded, size); }
int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_GBA);
    gk_init(api, "Game Boy Advance", audio_pause);
    pads_init();
    text("NANOOS GBA build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nGBA FAIL init\n"); publish(); return 1; }
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) {
        uint32_t r[16], d[12]; nano_fs_record(r); nano_fs_diag(d);
        text("\nstrict "); word(d[0]);
        for (unsigned i = 0; i < 16; ++i) { if (!(i & 3)) text("\n"); word(r[i]); }
        text("\nGBA FAIL mount\n"); publish(); return 1;
    }
    for (unsigned i = 0; i < 360; ++i) col_src[i] = (uint16_t)(i * 2 / 3);
    for (unsigned i = 0; i < 240; ++i) row_src[i] = (uint16_t)(i * 2 / 3);

    int slot = pick();
    if (slot < 0) { text(slot == -1 ? "\nGBA FAIL no cartridges found\n" : "\nGBA quit at picker\n"); publish(); return 0; }
    text("\nCART "); text(slots[slot]); text(" "); text(titles[slot]); text(" size "); word(sizes[slot]);
    cart = nano_fs_open(slots[slot]);
    if (!cart) { text("\nGBA FAIL open\n"); publish(); return 1; }
    nano_file_t *flag = nano_fs_open("/Apps/Data/GBA/interpreter.txt");
    int dynarec = !flag;
    if (flag) nano_fs_close(flag);
    text(dynarec ? "\nCPU dynarec" : "\nCPU interpreter");
    publish();

    uint32_t t0 = A->usec();
    const char *err = gba_core_start(sizes[slot], dynarec);
    text("\nSTART us "); word(A->usec() - t0); text("rom pages "); word(rom_pages);
    if (err) {
        uint32_t e[8], x[12]; nano_fs_lasterr(e); nano_fs_more(x);
        text("\nerr "); for (unsigned q = 0; q < 8; ++q) { if (q == 4) text("\nrec "); word(e[q]); }
        for (unsigned q = 0; q < 12; ++q) { if (!(q & 3)) text("\nmnt "); word(x[q]); }
        text("\nGBA FAIL "); text(err); text("\n"); publish(); return 1;
    }
    publish();

    static int16_t samples[2 * 2048];
    const uint32_t period = 16743u;                    /* 59.73 Hz */
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, wait_sum = 0, late = 0, touches_max = 0;
    uint32_t next = A->usec(), started = next;
    ui_meter_t meter = {0};
    int ok = 1;
    uint32_t shown = 0, skipped = 0, redraw = 0; unsigned skip_run = 0;
    {   /* the save beside the game, by the name other emulators use */
        static char sp[NSV_PATH_MAX], sa[NSV_PATH_MAX];
        const char *alt[] = { gks_path(sa, slots[slot], ".srm") ? sa : 0, 0 };
        if (gks_path(sp, slots[slot], ".sav")) gks_add_placed(sp, alt, save_region, gba_core_save_place);
    }
    for (;;) {
        nano_input_t in;
        nano_app_poll_input(&in);
        if (in.home_pressed) break;
        int n = 0, menu = 0;
        unsigned keys = touch_keys(&n, &menu);
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
        if (menu) {
            uint32_t p0 = A->usec();
            if (gk_menu() == GK_EXIT) break;
            started += A->usec() - p0; next = A->usec();   /* the pause is not play time */
            meter = (ui_meter_t){0}; redraw = 3; skip_next_frame = 0; skip_run = 0;
            continue;
        }

        uint32_t a = A->usec();
        unsigned got = 0, rate = 0;
        if (!gba_core_frame(keys, samples, 2048, &got, &rate)) { ok = 0; break; }
        uint32_t b = A->usec();
        audio_push(samples, got, rate);

        uint32_t c = A->usec(), d = c;
        if (!skip_next_frame) {
            wait_ready();
            c = A->usec();
            uint32_t *fb = A->lcd_back();
            if (gk_portrait()) gk_blit_p11(fb, gba_core_pixels(), 240, 0, 160);
            else {
                blit(fb, gba_core_pixels());
                if (shown < 2 || redraw) for (unsigned x = 0; x < OX; ++x) for (unsigned y = 0; y < 240; ++y) { fb[x * 240 + y] = 0xff000000u; fb[(431 - x) * 240 + y] = 0xff000000u; }
                ap_clear_outside(fb, OX, 0, 360, 240);
            }
            if (redraw) --redraw;
            draw_controls(fb);
            ui_meter(&meter, A->usec(), shown + 1, frames + 1, 5973u);
            gk_hud_frames(fb, frames + 1, shown + 1, 5973u);   /* frameskip: shown < run */
            present();
            d = A->usec();
            ++shown;
        } else ++skipped;

        uint32_t emu = b - a;
        emu_sum += emu; if (emu > emu_max) emu_max = emu;
        blit_sum += d - c; wait_sum += c - b;
        ++frames;
        gks_poll();
        next += period;
        int32_t slack = (int32_t)(next - A->usec());
        if (slack > 0) { while ((int32_t)(next - A->usec()) > 0) { A->lcd_service(); nano_app_audio_service(); } }
        else { ++late; if (slack < -(int32_t)(4 * period)) next = A->usec(); }
        /* auto frameskip: behind schedule -> emulate the next frame without drawing it (at most 2 in a row) */
        if (slack < 0 && skip_run < 2) { skip_next_frame = 1; ++skip_run; } else { skip_next_frame = 0; skip_run = 0; }
        if (frames == 60 || frames % 1800 == 0) {
            unsigned keep = used;
            uint32_t s[6]; gba_core_state(s);
            text("\nRUN frames "); word(frames); text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(blit_sum / frames); text("wait_avg "); word(wait_sum / frames); text("late "); word(late);
            text("pc/cpsr/syncs/romjit/ramjit/pages "); for (int i = 0; i < 6; ++i) word(s[i]);
            publish();
            used = keep;
        }
    }
    uint32_t secs = (A->usec() - started) / 1000000u;
    nano_app_audio_stop();
    gks_flush();
    uint32_t s[6]; gba_core_state(s);
    text("\nRUN frames "); word(frames); text("secs "); word(secs); text("skipped "); word(skipped);
    if (frames) { text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
                  text("blit_avg "); word(blit_sum / frames); text("wait_avg "); word(wait_sum / frames); }
    text("late "); word(late); text("touch_max "); word(touches_max);
    text("\nAUDIO ok/rate/resyncs "); word(audio_ok); word(audio_rate); word(audio_resyncs);
    text("\nCORE pc/cpsr/syncs/romjit/ramjit/pages "); for (int i = 0; i < 6; ++i) word(s[i]);
    text(ok && frames >= 60 ? "\nGBA PASS\n" : "\nGBA FAIL run\n");
    publish();
    nano_fs_close(cart);
    return 0;
}
