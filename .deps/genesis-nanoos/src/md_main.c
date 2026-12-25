/* Genesis (PicoDrive) on NanoOS: a cartridge picker, then the game 1:1 in
 * landscape with touch controls over it. Home quits back to NanoOS.
 * A report goes to the RAM mirrors (exported by the next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "md_core.h"
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */
#include "saves.h"

static const struct nanoos_api *A;

static char report[8192];
static unsigned used;
static void text(const char *s) { while (*s && used + 1 < sizeof report) report[used++] = *s++; }
static void word(uint32_t x) {
    if (used + 10 >= sizeof report) return;
    for (unsigned i = 0; i < 8; ++i) report[used++] = "0123456789abcdef"[(x >> (28 - i * 4)) & 15u];
    report[used++] = ' ';
}
static void publish(void) { report[used] = 0; rpt_mirror_write_live(report, used, rpt_sum(report, used)); if (A->dcache_clean) A->dcache_clean(); }

static void wait_ready(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
}
static void present(void) { if (A->dcache_clean) A->dcache_clean(); A->lcd_present(); A->lcd_service(); }
static void blit(uint32_t *fb, const uint16_t *src, const int v[4]) {
    int w = v[2], h = v[3];
    int ox = (432 - w) / 2, oy = (240 - h) / 2;
    for (int x = 0; x < w; ++x) {
        uint32_t *out = fb + (ox + x) * 240 + 239 - oy;
        const uint16_t *s = src + v[1] * 320 + v[0] + x;
        for (int y = 0; y < h; ++y, s += 320) {
            uint32_t p = *s;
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

/* Controls: the Arcade app's PicoDrive layout (chevron pad, A B C rising right, START). */
/* Portrait (game kit): the picture 240 wide at 4:3 (168 or 180 lines) in the top 180 rows. */
static unsigned held;
static void draw_controls(uint32_t *fb) { gk_controls(fb, held, 0); }
static void pads_init(void) {
    ap_layout_md(&gk.land, MD_UP, MD_DOWN, MD_LEFT, MD_RIGHT, MD_A, MD_B, MD_C, MD_START);
    ap_layout_md_portrait(&gk.port, MD_UP, MD_DOWN, MD_LEFT, MD_RIGHT, MD_A, MD_B, MD_C, MD_START);
    gk_set_portrait_picture(0, 180);
}
static unsigned touch_keys(int *n_out, int *menu) {
    held = gk_touch(n_out, menu);
    return held;
}
static void blit_portrait(uint32_t *fb, const uint16_t *src, const int v[4]) {
    unsigned h = (unsigned)v[3] * 3u / 4u;
    int y = (180 - (int)h) / 2;
    gk_set_portrait_picture(y, (int)h);
    const uint16_t *s = src + v[1] * 320 + v[0];
    if (v[2] == 320 && !((uintptr_t)s & 3u)) gk_blit_p43(fb, s, 320, y, h);
    else gk_blit_pscaled(fb, s, 320, (unsigned)v[2], (unsigned)v[3], y, h);
}

#define RING 16384u
static int16_t ring_buf[RING * 2];
static int16_t drain[2 * 2048];
static uint32_t wpos, audio_ok, audio_rate, audio_resyncs;
static void audio_pump(void) {
    unsigned rate = 0, got = md_core_audio(drain, 2048, &rate);
    if (!audio_ok) {
        if (!rate) return;
        memset(ring_buf, 0, sizeof ring_buf);
        audio_rate = rate;
        audio_ok = nano_app_audio_start(ring_buf, RING, rate, 1) ? 1u : 2u;
        wpos = nano_app_audio_position() + rate / 15u;
    }
    if (audio_ok != 1u) return;
    uint32_t play = nano_app_audio_position();
    uint32_t ahead = (wpos - play) % RING;
    if (ahead < audio_rate / 60u || ahead > RING / 2u) { wpos = play + audio_rate / 15u; ++audio_resyncs; }
    for (unsigned i = 0; i < got; ++i) {
        uint32_t w = (wpos + i) % RING;
        ring_buf[w * 2] = drain[i * 2]; ring_buf[w * 2 + 1] = drain[i * 2 + 1];
    }
    wpos += got;
    nano_app_audio_service();
}
/* game kit menu: silence the ring while paused, then write ahead of the player again */
static void audio_pause(int paused) {
    if (audio_ok != 1u) return;
    if (paused) memset(ring_buf, 0, sizeof ring_buf);
    else wpos = nano_app_audio_position() + audio_rate / 15u;
    if (A->dcache_clean) A->dcache_clean();
}

static const char *carts[] = {   /* [0] becomes Arcade's path when Arcade starts the game */
    "/Data/Genesis/Games/00/cart.bin", "/Data/Genesis/Games/01/cart.bin", "/Data/Genesis/Games/02/cart.bin",
    "/Data/Genesis/Games/03/cart.bin", "/Data/Genesis/Games/04/cart.bin", "/Data/Genesis/Games/05/cart.bin",
    "/Data/Genesis/Game.md",
};
#define NCARTS (sizeof carts / sizeof carts[0])
static char names[NCARTS][40];
static uint32_t sizes[NCARTS];
static void library_names(void) {
    static char lib[512];
    nano_file_t *f = nano_fs_open("/Data/Genesis/library.txt");
    if (!f) return;
    int n = nano_fs_pread(f, 0, lib, sizeof lib - 1);
    nano_fs_close(f);
    if (n <= 0) return;
    unsigned line = 0, k = 0;
    for (int i = 0; i < n && line < NCARTS - 1; ++i) {
        char ch = lib[i];
        if (ch == '\n' || ch == '\r') { if (k) { names[line][k] = 0; ++line; k = 0; } continue; }
        if (k + 1 < sizeof names[0] && ch >= 32 && ch < 127) names[line][k++] = ch;
    }
    if (k && line < NCARTS - 1) names[line][k] = 0;
}
static int pick(void) {
    if (gk_arcade()) {   /* Arcade chose the game: open exactly that file, no list */
        nano_file_t *f = nano_fs_open(gk_arcade());
        if (!f) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; }
        carts[0] = gk_arcade();
        sizes[0] = (uint32_t)nano_fs_size(f);
        nano_fs_close(f);
        { unsigned k = 0; for (; gk.L->title[k] && k < sizeof gk.L->title && k + 1 < sizeof names[0]; ++k) names[0][k] = gk.L->title[k]; names[0][k] = 0; }
        return 0;
    }
    int count = 0, idx[NCARTS];
    library_names();
    for (unsigned i = 0; i < NCARTS; ++i) {
        nano_file_t *f = nano_fs_open(carts[i]);
        if (!f) continue;
        sizes[i] = (uint32_t)nano_fs_size(f);
        if (!names[i][0] || i == NCARTS - 1) {
            char t[49] = {0};
            unsigned k = 0;
            if (nano_fs_pread(f, 0x150, t, 48) == 48) {   /* overseas title */
                for (unsigned j = 0; j < 48 && k + 1 < sizeof names[0]; ++j)
                    if (t[j] >= 32 && t[j] < 127 && !(t[j] == ' ' && (k == 0 || names[i][k - 1] == ' '))) names[i][k++] = t[j];
            }
            if (!k) names[i][k++] = '?';
            names[i][k] = 0;
        }
        nano_fs_close(f);
        idx[count++] = (int)i;
    }
    if (!count) return -1;
    static char size_txt[NCARTS][12];
    const char *list[NCARTS], *det[NCARTS];
    for (int r = 0; r < count; ++r) { list[r] = names[idx[r]]; ui_size_text(sizes[idx[r]], size_txt[r]); det[r] = size_txt[r]; }
    int r = ui_menu("Genesis", list, det, count);
    if (r < 0) return -2;
    ui_message("Genesis", names[idx[r]], "Loading...");
    return idx[r];
}

/* the cartridge's battery memory */
static uint8_t *save_region(uint32_t loaded, uint32_t *size) { (void)loaded; return md_core_save(size); }
int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_GENESIS);
    gk_init(api, "Genesis", audio_pause);
    pads_init();
    text("NANOOS GENESIS build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nMD FAIL init\n"); publish(); return 1; }
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nMD FAIL mount\n"); publish(); return 1; }

    int slot = pick();
    if (slot < 0) { text(slot == -1 ? "\nMD FAIL no cartridges found\n" : "\nMD quit at picker\n"); publish(); return 0; }
    text("\nCART "); text(carts[slot]); text(" "); text(names[slot]); text(" size "); word(sizes[slot]);
    publish();
    if (sizes[slot] < 0x200 || sizes[slot] > 8u * 1024 * 1024) { text("\nMD FAIL size\n"); publish(); return 1; }
    uint32_t t0 = A->usec();
    void *rom = md_rom_buffer(sizes[slot]);
    if (!rom) { text("\nMD FAIL no memory\n"); publish(); return 1; }
    nano_file_t *f = nano_fs_open(carts[slot]);
    uint32_t done = 0;
    while (f && done < sizes[slot]) {
        uint32_t n = sizes[slot] - done > 0x40000u ? 0x40000u : sizes[slot] - done;
        int got = nano_fs_pread(f, done, (uint8_t *)rom + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    if (f) nano_fs_close(f);
    text("\nREAD us "); word(A->usec() - t0); word(done);
    if (done != sizes[slot]) { text("\nMD FAIL read\n"); publish(); return 1; }
    const char *err = md_core_start(rom, sizes[slot]);
    if (err) { text("\nMD FAIL "); text(err); text("\n"); publish(); return 1; }
    text(md_core_period() == 20000u ? "\nREGION PAL" : "\nREGION NTSC");
    publish();

    const uint32_t period = md_core_period();
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0;
    uint32_t next = A->usec(), started = next;
    ui_meter_t meter = {0};
    int view[4];
    uint32_t redraw = 0;
    {   /* the save beside the game, by the name other emulators use */
        static char sp[NSV_PATH_MAX], sa[NSV_PATH_MAX];
        const char *alt[] = { gks_path(sa, carts[slot], ".sav") ? sa : 0, 0 };
        if (gks_path(sp, carts[slot], ".srm")) gks_add(sp, alt, save_region);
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
            meter = (ui_meter_t){0}; redraw = 3;
            continue;
        }
        uint32_t a = A->usec();
        md_core_frame(keys);
        uint32_t b = A->usec();
        audio_pump();
        wait_ready();
        uint32_t c = A->usec();
        uint32_t *fb = A->lcd_back();
        const uint16_t *px = md_core_pixels(view);
        if (frames < 2 || (redraw && !gk_portrait())) for (unsigned i = 0; i < 240u * 432u; ++i) fb[i] = 0xff000000u;
        if (redraw) --redraw;
        if (gk_portrait()) blit_portrait(fb, px, view);
        else {
            blit(fb, px, view);
            ap_clear_outside(fb, (432 - view[2]) / 2, (240 - view[3]) / 2, view[2], view[3]);
        }
        draw_controls(fb);
        ui_meter(&meter, A->usec(), frames, frames, period == 20000u ? 5000u : 5992u);
        gk_hud_frames(fb, frames + 1, frames + 1, period == 20000u ? 5000u : 5992u);   /* every frame is run and shown */
        present();
        uint32_t d = A->usec();
        uint32_t emu = b - a;
        emu_sum += emu; if (emu > emu_max) emu_max = emu;
        blit_sum += d - c;
        ++frames;
        gks_poll();
        next += period;
        int32_t slack = (int32_t)(next - A->usec());
        if (slack > 0) { while ((int32_t)(next - A->usec()) > 0) { A->lcd_service(); nano_app_audio_service(); } }
        else { ++late; if (slack < -(int32_t)(4 * period)) next = A->usec(); }
        if (frames == 60 || frames % 1800 == 0) {
            unsigned keep = used;
            text("\nRUN frames "); word(frames); text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(blit_sum / frames); text("late "); word(late);
            publish();
            used = keep;
        }
    }
    uint32_t secs = (A->usec() - started) / 1000000u;
    nano_app_audio_stop();
    gks_flush();
    text("\nRUN frames "); word(frames); text("secs "); word(secs);
    if (frames) { text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max); text("blit_avg "); word(blit_sum / frames); }
    text("late "); word(late); text("touch_max "); word(touches_max);
    text("\nVIEW "); for (int i = 0; i < 4; ++i) word((uint32_t)view[i]);
    text("\nAUDIO ok/rate/resyncs "); word(audio_ok); word(audio_rate); word(audio_resyncs);
    text(frames >= 60 ? "\nMD PASS\n" : "\nMD FAIL run\n");
    publish();
    return 0;
}
