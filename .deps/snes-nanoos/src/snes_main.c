/* Super Nintendo (snes9x2002) on NanoOS: a cartridge picker, then the game 1:1 in
 * landscape (256x224 centred) with touch controls over it. Home quits back to NanoOS.
 * A report goes to the RAM mirrors (exported by the next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "snes_core.h"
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

/* ---------- screen (landscape 432x240: fb[x * 240 + 239 - y]) ---------- */
static int OX = 88, OY = 8, VW = 256, VH = 224;
static inline uint32_t rgb(uint32_t p) {
    uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
    return 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
}
#ifndef SNES_FAST_BLIT
#define SNES_FAST_BLIT 0   /* 1: colour conversion by three small tables (same pixels, fewer instructions) */
#endif
#if SNES_FAST_BLIT
static uint32_t cv_r[32], cv_g[64], cv_b[32];
static inline uint32_t rgb_t(uint32_t p) { return cv_r[p >> 11] | cv_g[(p >> 5) & 63u] | cv_b[p & 31u]; }
static void cv_init(void) {
    for (uint32_t r = 0; r < 32; ++r) cv_r[r] = 0xff000000u | (r << 19 | (r >> 2) << 16);
    for (uint32_t g = 0; g < 64; ++g) cv_g[g] = g << 10 | (g >> 4) << 8;
    for (uint32_t b = 0; b < 32; ++b) cv_b[b] = b << 3 | b >> 2;
}
#endif
static void blit(uint32_t *fb, const uint16_t *src) {
#if SNES_FAST_BLIT
    if (!cv_r[31]) cv_init();
#define RGB(p) rgb_t(p)
#else
#define RGB(p) rgb(p)
#endif
    /* strips of 16 columns: each source row piece is one 32-byte cache line, read once,
       and the 16 output columns are each written in memory order (fb is uncached: never read) */
    for (int x0 = 0; x0 < VW; x0 += 16) {
        uint32_t *o = fb + (OX + x0) * 240 + 239 - OY;
        const uint32_t *s = (const uint32_t *)(src + x0);
        for (int y = 0; y < VH; ++y, s += SN_PITCH / 2, --o) {
            for (unsigned k = 0; k < 8; ++k) {
                uint32_t w = s[k];
                o[(2 * k) * 240] = RGB(w & 0xffffu);
                o[(2 * k + 1) * 240] = RGB(w >> 16);
            }
        }
    }
#undef RGB
}

/* ---------- controls (gk.land; gk.port under the picture scaled to 240 wide) ---------- */
static unsigned held;
static const uint16_t *pad_src;
/* the pixel under a control, from the game picture in cached RAM (black outside it) */
static uint32_t pad_base(int x, int y) {
    if ((unsigned)(x - OX) >= (unsigned)VW || (unsigned)(y - OY) >= (unsigned)VH) return 0xff000000u;
    return rgb(pad_src[(y - OY) * SN_PITCH + (x - OX)]);
}
static void draw_controls(uint32_t *fb, const uint16_t *src) {
    pad_src = src;
    gk_controls(fb, held, pad_base);   /* portrait: over black, base unused */
}
#define PIC_P 210   /* portrait picture area: 256x224 -> 240x210 (other sizes keep the aspect inside it) */
static void pads_init(void) {
    ap_layout_snes(&gk.land, SN_UP, SN_DOWN, SN_LEFT, SN_RIGHT, SN_A, SN_B, SN_X, SN_Y, SN_L, SN_R, SN_SELECT, SN_START);
    ap_layout_snes_portrait(&gk.port, PIC_P, SN_UP, SN_DOWN, SN_LEFT, SN_RIGHT, SN_A, SN_B, SN_X, SN_Y, SN_L, SN_R, SN_SELECT, SN_START);
    gk_set_portrait_picture(0, PIC_P);
}
static unsigned touch_keys(int *n_out, int *menu) {
    held = gk_touch(n_out, menu);
    return held;
}
static void blit_portrait(uint32_t *fb, const uint16_t *src, int w, int h) {
    int rows = w > 0 ? h * 240 / w : PIC_P;   /* square pixels; 512-wide modes: 2:1 */
    if (w > 256) rows = h * 240 / (w / 2);
    if (h > 239 && w <= 256) rows = h * 240 / 256;
    if (rows > PIC_P) rows = PIC_P;
    if (rows < 1) rows = 1;
    gk_set_portrait_picture((PIC_P - rows) / 2, rows);
    gk_blit_pscaled(fb, src, SN_PITCH, (unsigned)w, (unsigned)h, (PIC_P - rows) / 2, (unsigned)rows);
}

/* ---------- audio: stereo ring, the Genesis app's path ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static int16_t drain[2 * 2048];
static uint32_t wpos, audio_ok, audio_rate, audio_resyncs;
static void audio_pump(void) {
    unsigned rate = 0, got = sn_core_audio(drain, 2048, &rate);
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

/* ---------- cartridges: /Data/SNES/Games/NN/cart.sfc, names in /Data/SNES/library.txt ---------- */
#define NCARTS 13
static char carts[NCARTS][256];
static char names[NCARTS][40];
static uint32_t sizes[NCARTS];
static void cart_paths(void) {
    for (unsigned i = 0; i < NCARTS - 1; ++i) {
        memcpy(carts[i], "/Data/SNES/Games/00/cart.sfc", 29);
        carts[i][17] = (char)('0' + i / 10); carts[i][18] = (char)('0' + i % 10);
    }
    memcpy(carts[NCARTS - 1], "/Data/SNES/Game.sfc", 20);
}
static void library_names(void) {
    static char lib[1024];
    nano_file_t *f = nano_fs_open("/Data/SNES/library.txt");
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
/* the cartridge's internal title (LoROM 0x7fc0 or HiROM 0xffc0, after an optional 512-byte header) */
static void header_name(nano_file_t *f, uint32_t size, char *out) {
    uint32_t skip = (size & 0x7fff) == 0x200 ? 0x200u : 0u;
    static const uint32_t at[2] = {0x7fc0, 0xffc0};
    unsigned k = 0;
    for (int h = 0; h < 2 && !k; ++h) {
        char t[21] = {0};
        if (nano_fs_pread(f, skip + at[h], t, 21) != 21) continue;
        int ok = 1;
        for (int j = 0; j < 21; ++j) if (t[j] && (t[j] < 32 || t[j] >= 127)) ok = 0;
        if (!ok) continue;
        for (unsigned j = 0; j < 21 && k + 1 < 40; ++j)
            if (t[j] >= 32 && !(t[j] == ' ' && (k == 0 || out[k - 1] == ' '))) out[k++] = t[j];
        while (k && out[k - 1] == ' ') --k;
    }
    if (!k) out[k++] = '?';
    out[k] = 0;
}
static int pick(void) {
    if (gk_arcade()) {   /* Arcade chose the game: open exactly that file, no list */
        nano_file_t *f = nano_fs_open(gk_arcade());
        if (!f) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; }
        unsigned n = 0; for (const char *p = gk_arcade(); p[n] && n + 1 < sizeof carts[0]; ++n) carts[0][n] = p[n];
        carts[0][n] = 0;
        sizes[0] = (uint32_t)nano_fs_size(f);
        nano_fs_close(f);
        { unsigned k = 0; for (; gk.L->title[k] && k < sizeof gk.L->title && k + 1 < sizeof names[0]; ++k) names[0][k] = gk.L->title[k]; names[0][k] = 0; }
        return 0;
    }
    int count = 0, idx[NCARTS];
    cart_paths();
    library_names();
    for (unsigned i = 0; i < NCARTS; ++i) {
        nano_file_t *f = nano_fs_open(carts[i]);
        if (!f) continue;
        sizes[i] = (uint32_t)nano_fs_size(f);
        if (!names[i][0] || i == NCARTS - 1) header_name(f, sizes[i], names[i]);
        nano_fs_close(f);
        idx[count++] = (int)i;
    }
    if (!count) return -1;
#ifdef NANO_EMU_FILES_ADDR
#ifndef EMU_SLOT
#define EMU_SLOT 0
#endif
    return idx[EMU_SLOT < count ? EMU_SLOT : 0];   /* NanoEmu: no touch input */
#endif
    static char size_txt[NCARTS][12];
    const char *list[NCARTS], *det[NCARTS];
    for (int r = 0; r < count; ++r) { list[r] = names[idx[r]]; ui_size_text(sizes[idx[r]], size_txt[r]); det[r] = size_txt[r]; }
    int r = ui_menu("Super Nintendo", list, det, count);
    if (r < 0) return -2;
    ui_message("Super Nintendo", names[idx[r]], "Loading...");
    return idx[r];
}

/* the cartridge's battery memory */
static uint8_t *save_region(uint32_t loaded, uint32_t *size) { (void)loaded; return sn_core_save(size); }
int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_SNES);
    gk_init(api, "Super Nintendo", audio_pause);
    pads_init();
    text("NANOOS SNES build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nSN FAIL init\n"); publish(); return 1; }
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nSN FAIL mount\n"); publish(); return 1; }

    int slot = pick();
    if (slot < 0) {
        if (slot == -1) { ui_message("Super Nintendo", "No games found", "Put them in /Data/SNES/Games"); uint32_t t = A->usec(); while (A->usec() - t < 3000000u) A->lcd_service(); }
        text(slot == -1 ? "\nSN FAIL no cartridges found\n" : "\nSN quit at picker\n"); publish(); return 0;
    }
    text("\nCART "); text(carts[slot]); text(" "); text(names[slot]); text(" size "); word(sizes[slot]);
    publish();
    if (sizes[slot] < 0x8000 || sizes[slot] > 0x600200u) { text("\nSN FAIL size\n"); publish(); return 1; }
    const char *err = sn_core_init();
    if (err) { text("\nSN FAIL "); text(err); text("\n"); publish(); ui_message("Super Nintendo", "Out of memory", err); return 1; }
    uint32_t t0 = A->usec();
    uint8_t *file = malloc(sizes[slot]);
    if (!file) { text("\nSN FAIL no memory for the cartridge\n"); publish(); return 1; }
    nano_file_t *f = nano_fs_open(carts[slot]);
    uint32_t done = 0;
    while (f && done < sizes[slot]) {
        uint32_t n = sizes[slot] - done > 0x40000u ? 0x40000u : sizes[slot] - done;
        int got = nano_fs_pread(f, done, file + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    if (f) nano_fs_close(f);
    text("\nREAD us "); word(A->usec() - t0); word(done);
    if (done != sizes[slot]) { text("\nSN FAIL read\n"); publish(); free(file); return 1; }
    err = sn_core_start(file, sizes[slot]);
    free(file);
    if (err) { text("\nSN FAIL "); text(err); text("\n"); publish(); ui_message("Super Nintendo", names[slot], err); return 1; }
    text("\nTITLE "); text(sn_core_title());
    text(sn_core_period() == 20000u ? "\nREGION PAL" : "\nREGION NTSC");
    { uint32_t u, fr, lg, nb; nano_heap_stats(&u, &fr, &lg, &nb); text("\nHEAP used/free/largest "); word(u); word(fr); word(lg); }
    publish();

    const uint32_t period = sn_core_period();
    uint32_t frames = 0, shown = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0, skipped_run = 0;
    uint32_t next = A->usec(), started = next;
    ui_meter_t meter = {0};
    uint32_t redraw = 0;   /* frames to repaint fully after the menu */
    int view[4], behind = 0;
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
        if (menu) {
            uint32_t p0 = A->usec();
            if (gk_menu() == GK_EXIT) break;
            started += A->usec() - p0; next = A->usec();   /* the pause is not play time */
            meter = (ui_meter_t){0}; redraw = 3;
            continue;
        }
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
        /* auto frameskip: when behind, run up to 3 frames in a row without drawing them */
        int render = !behind || skipped_run >= 3 || frames < 2;
        skipped_run = render ? 0 : skipped_run + 1;
        uint32_t a = A->usec();
        sn_core_frame(keys, render);
        uint32_t b = A->usec();
        audio_pump();
        ui_meter(&meter, A->usec(), shown, frames + 1, period == 20000u ? 5000u : 6010u);
        uint32_t c = b, d = b;
        if (render) {
            wait_ready();
            c = A->usec();
            uint32_t *fb = A->lcd_back();
            const uint16_t *px = sn_core_pixels(view);
            VW = view[2]; VH = view[3]; OX = (432 - VW) / 2; OY = (240 - VH) / 2;
            if (shown < 2 || (redraw && !gk_portrait())) for (unsigned i = 0; i < 240u * 432u; ++i) fb[i] = 0xff000000u;
            if (redraw) --redraw;
            if (gk_portrait()) blit_portrait(fb, px, VW, VH);
            else {
                blit(fb, px);
                ap_clear_outside(fb, OX, OY, VW, VH);
            }
            draw_controls(fb, px);
            gk_hud_frames(fb, frames + 1, shown + 1, period == 20000u ? 5000u : 6010u);   /* frameskip: shown < run */
            present();
            d = A->usec();
            ++shown;
        }
        uint32_t emu = b - a;
        emu_sum += emu; if (emu > emu_max) emu_max = emu;
        blit_sum += d - c;
        ++frames;
        gks_poll();
        next += period;
        int32_t slack = (int32_t)(next - A->usec());
        behind = slack < 0;
        if (slack > 0) { while ((int32_t)(next - A->usec()) > 0) { A->lcd_service(); nano_app_audio_service(); } }
        else { ++late; if (slack < -(int32_t)(4 * period)) next = A->usec(); }
        if (frames == 60 || frames % 600 == 0) {
            unsigned keep = used;
            uint32_t secs10 = (A->usec() - started) / 100000u;
            text("\nRUN frames "); word(frames); text("shown "); word(shown); text("tenths "); word(secs10);
            text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(shown ? blit_sum / shown : 0); text("late "); word(late);
            text("fps/speed "); word(meter.fps); word(meter.speed);
            publish();
            used = keep;
        }
    }
    uint32_t secs = (A->usec() - started) / 1000000u;
    nano_app_audio_stop();
    gks_flush();
    text("\nRUN frames "); word(frames); text("shown "); word(shown); text("secs "); word(secs);
    if (frames) { text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max); text("blit_avg "); word(shown ? blit_sum / shown : 0); }
    text("late "); word(late); text("touch_max "); word(touches_max);
    text("\nVIEW "); for (int i = 0; i < 4; ++i) word((uint32_t)view[i]);
    text("\nAUDIO ok/rate/resyncs "); word(audio_ok); word(audio_rate); word(audio_resyncs);
    text(frames >= 60 ? "\nSN PASS\n" : "\nSN FAIL run\n");
    publish();
    return 0;
}
