/* NES (QuickNES) on NanoOS: a cartridge picker, then the game 1:1 in landscape
 * (256x224, 8 overscan lines cropped top and bottom) with touch controls over it.
 * Home quits back to NanoOS. A report goes to the RAM mirrors (exported by the
 * next NanoOS launch). Built from the Genesis app (genesis-nanoos/src/md_main.c). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "nes_core.h"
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

/* ---------- screen: kernel landscape 432x240, fb[x * 240 + 239 - y] ---------- */
#define OX 88    /* 256 wide picture centred on 432 */
#define OY 8     /* 224 lines (NES lines 8..231) centred on 240 */
#define VW 256
#define VH 224
#define CROP 8
/* One screen column at a time, written in ascending address order (the frame buffer
 * is uncached and never read back); the source rows of 32 neighbouring columns share
 * cache lines, ~7 KB, so the 8-bit picture is read from L1. */
static void blit(uint32_t *fb, const uint8_t *src, long pitch, const uint32_t *pal) {
    const uint8_t *bottom = src + (CROP + VH - 1) * pitch;
    for (int x = 0; x < VW; ++x) {
        uint32_t *o = fb + (OX + x) * 240 + 239 - (OY + VH - 1);
        const uint8_t *s = bottom + x;
        for (int y = 0; y < VH; y += 4) {
            o[0] = pal[s[0]]; o[1] = pal[s[-pitch]]; o[2] = pal[s[-2 * pitch]]; o[3] = pal[s[-3 * pitch]];
            o += 4; s -= 4 * pitch;
        }
    }
}

/* ---------- controls: arrow pad, B and A, SELECT and START (gk.land; gk.port under a 240x210 picture) ---------- */
static unsigned held;
static const uint8_t *pad_src;
static long pad_pitch;
static const uint32_t *pad_pal;
/* the pixel under a control, from the cached 8-bit picture (black outside it) */
static uint32_t pad_base(int x, int y) {
    if ((unsigned)(x - OX) >= (unsigned)VW || (unsigned)(y - OY) >= (unsigned)VH) return 0xff000000u;
    return pad_pal[pad_src[(y - OY + CROP) * pad_pitch + (x - OX)]];
}
static void draw_controls(uint32_t *fb, const uint8_t *src, long pitch, const uint32_t *pal) {
    pad_src = src; pad_pitch = pitch; pad_pal = pal;
    gk_controls(fb, held, pad_base);   /* portrait: over black, base unused */
}
#define PIC_P 210   /* portrait picture: 256x224 -> 240x210 */
static void pads_init(void) {
    ap_layout_nes(&gk.land, NES_UP, NES_DOWN, NES_LEFT, NES_RIGHT, NES_A, NES_B, NES_SELECT, NES_START);
    ap_layout_ab_portrait(&gk.port, PIC_P, NES_UP, NES_DOWN, NES_LEFT, NES_RIGHT, NES_A, NES_B, NES_SELECT, NES_START);
    gk_set_portrait_picture(0, PIC_P);
}
static unsigned touch_keys(int *n_out, int *menu) {
    unsigned k = gk_touch(n_out, menu);
    if ((k & (NES_LEFT | NES_RIGHT)) == (NES_LEFT | NES_RIGHT)) k &= ~(unsigned)(NES_LEFT | NES_RIGHT);
    if ((k & (NES_UP | NES_DOWN)) == (NES_UP | NES_DOWN)) k &= ~(unsigned)(NES_UP | NES_DOWN);
    held = k;
    return k;
}

/* ---------- audio: the Genesis app's stereo ring ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static int16_t drain[2 * 2048];
static uint32_t wpos, audio_ok, audio_rate, audio_resyncs;
static void audio_pump(void) {
    unsigned rate = 0, got = nes_core_audio(drain, 2048, &rate);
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

/* ---------- game library: /Data/NES/Games/NN/cart.bin + /Data/NES/library.txt ---------- */
static const char *carts[] = {   /* [0] becomes Arcade's path when Arcade starts the game */
    "/Data/NES/Games/00/cart.bin", "/Data/NES/Games/01/cart.bin", "/Data/NES/Games/02/cart.bin",
    "/Data/NES/Games/03/cart.bin", "/Data/NES/Games/04/cart.bin", "/Data/NES/Games/05/cart.bin",
    "/Data/NES/Games/06/cart.bin", "/Data/NES/Games/07/cart.bin", "/Data/NES/Games/08/cart.bin",
    "/Data/NES/Games/09/cart.bin", "/Data/NES/Games/10/cart.bin", "/Data/NES/Games/11/cart.bin",
    "/Data/NES/Game.nes",
};
#define NCARTS (sizeof carts / sizeof carts[0])
static char names[NCARTS][48];
static uint32_t sizes[NCARTS];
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
    for (unsigned i = 0; i < NCARTS; ++i) {
        nano_file_t *f = nano_fs_open(carts[i]);
        if (!f) continue;
        sizes[i] = (uint32_t)nano_fs_size(f);
        nano_fs_close(f);
        if (i == NCARTS - 1 || !ui_library_name("/Data/NES/library.txt", (int)i, names[i], sizeof names[i])) {
            const char *t = i == NCARTS - 1 ? "Game.nes" : "Game ";
            unsigned k = 0; while (t[k]) { names[i][k] = t[k]; ++k; }
            if (i != NCARTS - 1) { names[i][k++] = (char)('0' + i / 10); names[i][k++] = (char)('0' + i % 10); }
            names[i][k] = 0;
        }
        idx[count++] = (int)i;
    }
    if (!count) return -1;
#ifdef NANO_EMU_FILES_ADDR
#ifndef NES_EMU_GAME
#define NES_EMU_GAME 0
#endif
    return idx[NES_EMU_GAME < count ? NES_EMU_GAME : 0];   /* NanoEmu: no touch, take a fixed game */
#endif
    static char size_txt[NCARTS][12];
    const char *list[NCARTS], *det[NCARTS];
    for (int r = 0; r < count; ++r) { list[r] = names[idx[r]]; ui_size_text(sizes[idx[r]], size_txt[r]); det[r] = size_txt[r]; }
    int r = ui_menu("NES", list, det, count);
    if (r < 0) return -2;
    return idx[r];
}

#ifdef NANO_EMU_FILES_ADDR
/* NanoEmu test only: a scripted pad so the dumped frames get past the title screens */
static unsigned autoplay(uint32_t f) {
    if ((f >= 240 && f < 246) || (f >= 420 && f < 426) || (f >= 600 && f < 606)) return NES_START;
    if ((f >= 780 && f < 786) || (f >= 900 && f < 906)) return NES_A;
    if (f >= 1000) {   /* map: tap right, then A; in a level: run right, jumping now and then */
        uint32_t k = (f - 1000u) % 150u;
        if (k < 8u) return NES_RIGHT;
        if (k >= 30u && k < 36u) return NES_A;
        if (k >= 60u) return NES_RIGHT | NES_B | ((k % 50u) < 15u ? NES_A : 0u);
    }
    return 0;
}
#endif

/* the cartridge's battery memory */
static uint8_t *save_region(uint32_t loaded, uint32_t *size) { (void)loaded; return nes_core_save(size); }
int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_NES);
    gk_init(api, "NES", audio_pause);
    pads_init();
    text("NANOOS NES build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nNES FAIL init\n"); publish(); return 1; }
    if (gk_status_screens()) ui_message("NES", "Starting", "Opening disk...");
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nNES FAIL mount\n"); publish(); ui_message("NES", "Could not open the disk", "Press Home"); return 1; }

    int slot = pick();
    if (slot < 0) {
        text(slot == -1 ? "\nNES FAIL no cartridges found\n" : "\nNES quit at picker\n"); publish();
        if (slot == -1) {
            ui_message("NES", "No games in /Data/NES/Games", "Press Home");
            for (;;) { nano_input_t in; nano_app_poll_input(&in); if (in.home_pressed) break; A->delay_us(20000); }
        }
        return 0;
    }
    if (gk_status_screens()) ui_message("NES", names[slot], "Loading...");
    text("\nCART "); text(carts[slot]); text(" "); text(names[slot]); text(" size "); word(sizes[slot]);
    publish();
    if (sizes[slot] < 16 + 0x2000 || sizes[slot] > 4u * 1024 * 1024) { text("\nNES FAIL size\n"); publish(); ui_message("NES", "Not an NES cartridge", "Press Home"); return 1; }
    uint32_t t0 = A->usec();
    uint8_t *rom = (uint8_t *)malloc(sizes[slot]);
    if (!rom) { text("\nNES FAIL no memory\n"); publish(); return 1; }
    nano_file_t *f = nano_fs_open(carts[slot]);
    uint32_t done = 0;
    while (f && done < sizes[slot]) {
        uint32_t n = sizes[slot] - done > 0x40000u ? 0x40000u : sizes[slot] - done;
        int got = nano_fs_pread(f, done, rom + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    if (f) nano_fs_close(f);
    text("\nREAD us "); word(A->usec() - t0); word(done);
    if (done != sizes[slot]) { text("\nNES FAIL read\n"); publish(); ui_message("NES", "Could not read the game", "Press Home"); return 1; }
    if (memcmp(rom, "NES\x1a", 4)) { text("\nNES FAIL no iNES header\n"); publish(); ui_message("NES", "Not an iNES (.nes) file", "Press Home"); return 1; }
    const char *err = nes_core_start(rom, sizes[slot]);
    free(rom);   /* QuickNES keeps its own copy of PRG and CHR */
    text("\nMAPPER "); word(nes_core_info(0)); text("PRG "); word(nes_core_info(1)); text("CHR "); word(nes_core_info(2));
    if (err) {
        text("\nNES FAIL "); text(err); text("\n"); publish();
        ui_message("NES", err, "Press Home");
        for (;;) { nano_input_t in; nano_app_poll_input(&in); if (in.home_pressed) break; A->delay_us(20000); }
        return 1;
    }
    { uint32_t u, fr, l, b; nano_heap_stats(&u, &fr, &l, &b); text("\nHEAP used/free/largest "); word(u); word(fr); word(l); }
    publish();

    const uint32_t period = nes_core_period();
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0;
    uint32_t next = A->usec(), started = next;
    ui_meter_t meter = {0};
    uint32_t redraw = 0;   /* frames to repaint fully after the menu */
    {   /* the save beside the game, by the name other emulators use */
        static char sp[NSV_PATH_MAX], sa[NSV_PATH_MAX];
        const char *alt[] = { gks_path(sa, carts[slot], ".srm") ? sa : 0, 0 };
        if (gks_path(sp, carts[slot], ".sav")) gks_add(sp, alt, save_region);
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
#ifdef NANO_EMU_FILES_ADDR
        keys |= autoplay(frames); held = keys;
#endif
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
        uint32_t a = A->usec();
        nes_core_frame(keys);
        uint32_t b = A->usec();
        audio_pump();
        wait_ready();
        uint32_t c = A->usec();
        uint32_t *fb = A->lcd_back();
        long pitch;
        const uint8_t *px = nes_core_pixels(&pitch);
        const uint32_t *pal = nes_core_palette();
        if (gk_portrait()) gk_blit_p8(fb, px + CROP * pitch, (unsigned)pitch, pal, VW, VH, 0, PIC_P);
        else {
            if (frames < 6 || redraw) ap_clear_outside(fb, OX, OY, VW, VH);
            blit(fb, px, pitch, pal);
        }
        if (redraw) --redraw;
        draw_controls(fb, px, pitch, pal);
        ui_meter(&meter, A->usec(), frames, frames, 6010u);
        gk_hud_frames(fb, frames + 1, frames + 1, 6010u);   /* every frame is run and shown */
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
        if (frames == 60 || frames % 600 == 0) {
            unsigned keep = used;
            text("\nRUN frames "); word(frames); text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(blit_sum / frames); text("late "); word(late); text("fps "); word(meter.fps);
            text("errors "); word(nes_core_info(3));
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
    text("\nAUDIO ok/rate/resyncs "); word(audio_ok); word(audio_rate); word(audio_resyncs);
    text(frames >= 60 ? "\nNES PASS\n" : "\nNES FAIL run\n");
    publish();
    return 0;
}
