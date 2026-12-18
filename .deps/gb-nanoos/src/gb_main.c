/* Game Boy / Game Boy Color (Walnut-CGB) on NanoOS: a cartridge picker, then the
 * game scaled to 266x240 (nearest neighbour, centred) in landscape with touch
 * controls over it. Home quits back to NanoOS (saving battery RAM first).
 * Library: /Data/GameBoy/library.txt (one name per line) and
 * /Data/GameBoy/Games/NN/cart.bin, optional NN/save.bin (32 KiB, zero-filled); from Arcade
 * also any file it names, saved to "<name>.sav" beside it when that file exists.
 * A report goes to the RAM mirrors (exported by the next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "gb_core.h"
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */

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

/* ---------- picture: 160x144 -> 266x240, centred on 432x240 ---------- */
#define OW 266
#define OX ((432 - OW) / 2)
static uint16_t col_src[OW];          /* output column -> source column * GB_H */
static uint8_t row_src[240];          /* fb word index i (y = 239 - i) -> source row */
static void scale_tables(void) {
    for (int x = 0; x < OW; ++x) col_src[x] = (uint16_t)((x * GB_W / OW) * GB_H);
    for (int i = 0; i < 240; ++i) row_src[i] = (uint8_t)((239 - i) * GB_H / 240);
}
static void blit(uint32_t *fb, const uint32_t *pic) {
    /* the picture is column-major in cached RAM; every frame-buffer column is written in memory order */
    for (int x = 0; x < OW; ++x) {
        const uint32_t *s = pic + col_src[x];
        uint32_t *o = fb + (OX + x) * 240;
        for (int i = 0; i < 240; i += 4) {
            o[i] = s[row_src[i]]; o[i + 1] = s[row_src[i + 1]];
            o[i + 2] = s[row_src[i + 2]]; o[i + 3] = s[row_src[i + 3]];
        }
    }
}

/* ---------- controls: D-pad, B, A, SELECT, START (gk.land; gk.port under a 240x216 picture) ---------- */
static unsigned held;
static const uint32_t *pad_src;
static uint32_t pad_base(int x, int y) {   /* the pixel under a control, from cached RAM */
    if ((unsigned)(x - OX) >= (unsigned)OW || (unsigned)y >= 240u) return 0xff000000u;
    return pad_src[col_src[x - OX] + row_src[239 - y]];
}
static void draw_controls(uint32_t *fb) {
    pad_src = gb_core_pixels();
    gk_controls(fb, held, pad_base);   /* portrait: over black, base unused */
}
#define PIC_P 216   /* portrait picture: 160x144 -> 240x216 */
static void pads_init(void) {
    ap_layout_gb(&gk.land, GB_UP, GB_DOWN, GB_LEFT, GB_RIGHT, GB_A, GB_B, GB_SELECT, GB_START);
    ap_layout_ab_portrait(&gk.port, PIC_P, GB_UP, GB_DOWN, GB_LEFT, GB_RIGHT, GB_A, GB_B, GB_SELECT, GB_START);
    gk_set_portrait_picture(0, PIC_P);
}
static unsigned touch_keys(int *n_out, int *menu) {
    unsigned k = gk_touch(n_out, menu);
    if ((k & (GB_LEFT | GB_RIGHT)) == (GB_LEFT | GB_RIGHT)) k &= ~(unsigned)(GB_LEFT | GB_RIGHT);
    if ((k & (GB_UP | GB_DOWN)) == (GB_UP | GB_DOWN)) k &= ~(unsigned)(GB_UP | GB_DOWN);
    held = k;
    return k;
}

/* ---------- audio: the Genesis app's stereo ring ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static uint32_t wpos, audio_ok, audio_rate, audio_resyncs;
static void audio_pump(void) {
    unsigned rate = 0, got = 0;
    const int16_t *s = gb_core_audio(&got, &rate);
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
        ring_buf[w * 2] = s[i * 2]; ring_buf[w * 2 + 1] = s[i * 2 + 1];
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

/* ---------- library ---------- */
#define MAXG 32
static char paths[MAXG][256], names[MAXG][48];
static uint32_t sizes[MAXG];
static uint8_t color[MAXG];
static int lib_slot[MAXG];   /* NN of a Games/NN/cart.bin, -1 for a file under its own name */
static void library_names(void) {
    static char lib[4096];
    nano_file_t *f = nano_fs_open("/Data/GameBoy/library.txt");
    if (!f) return;
    int n = nano_fs_pread(f, 0, lib, sizeof lib - 1);
    nano_fs_close(f);
    if (n <= 0) return;
    unsigned line = 0, k = 0;
    for (int i = 0; i < n && line < MAXG; ++i) {
        char ch = lib[i];
        if (ch == '\n') { names[line][k] = 0; ++line; k = 0; continue; }
        if (ch == '\r') continue;
        if (k + 1 < sizeof names[0] && ch >= 32 && ch < 127) names[line][k++] = ch;
    }
    if (line < MAXG) names[line][k] = 0;
}
static void slot_path(char *p, int i, const char *file) {
    strcpy(p, "/Data/GameBoy/Games/00/");
    p[20] = (char)('0' + i / 10); p[21] = (char)('0' + i % 10);
    strcat(p, file);
}
static int scan(void) {
    int count = 0;
    library_names();
    for (int i = 0; i < MAXG; ++i) {
        char p[40];
        slot_path(p, i, "cart.bin");
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        uint32_t size = (uint32_t)nano_fs_size(f);
        uint8_t h[0x50];
        int ok = nano_fs_pread(f, 0x100, h, sizeof h) == (int)sizeof h;
        nano_fs_close(f);
        if (!ok) continue;
        memcpy(paths[count], p, sizeof p);
        sizes[count] = size;
        color[count] = (h[0x43] & 0x80) != 0;
        lib_slot[count] = i;
        if (names[i][0]) memmove(names[count], names[i], sizeof names[0]);
        else {   /* header title */
            unsigned k = 0;
            for (unsigned j = 0x34; j < 0x44 && h[j] >= 32 && h[j] < 127; ++j) names[count][k++] = (char)h[j];
            if (!k) names[count][k++] = '?';
            names[count][k] = 0;
        }
        ++count;
    }
    return count;
}
/* Arcade chose the game: exactly that file, no list */
static int arcade_game(void) {
    const char *path = gk_arcade();
    nano_file_t *f = nano_fs_open(path);
    if (!f) return 0;
    sizes[0] = (uint32_t)nano_fs_size(f);
    uint8_t h[0x50];
    int ok = nano_fs_pread(f, 0x100, h, sizeof h) == (int)sizeof h;
    nano_fs_close(f);
    if (!ok || strlen(path) >= sizeof paths[0]) return 0;
    memcpy(paths[0], path, strlen(path) + 1);
    color[0] = (h[0x43] & 0x80) != 0;
    lib_slot[0] = -1;
    for (int i = 0; i < MAXG; ++i) { char p[40]; slot_path(p, i, "cart.bin"); if (!strcmp(p, path)) lib_slot[0] = i; }
    unsigned k = 0;
    for (; k < sizeof gk.L->title && k + 1 < sizeof names[0] && gk.L->title[k]; ++k) names[0][k] = gk.L->title[k];
    names[0][k] = 0;
    return 1;
}
/* The battery save: a slot's NN/save.bin; for a file under its own name, "<name>.sav" beside it.
 * Either is only used if it already exists (32 KiB, blank or written by us). */
static int save_path(char *out, unsigned cap, int i) {
    if (lib_slot[i] >= 0) { slot_path(out, lib_slot[i], "save.bin"); return 1; }
    size_t n = strlen(paths[i]), dot = n;
    while (dot && paths[i][dot - 1] != '.' && paths[i][dot - 1] != '/') --dot;
    if (!dot || paths[i][dot - 1] != '.' || dot + 4 > cap) return 0;
    memcpy(out, paths[i], dot); memcpy(out + dot, "sav", 4);
    return 1;
}
static int pick(int count) {
    if (gk_arcade()) return 0;   /* arcade_game filled entry 0 */
#ifdef NANO_EMU_FILES_ADDR
#ifndef GB_EMU_PICK
#define GB_EMU_PICK 0
#endif
    return GB_EMU_PICK < count ? GB_EMU_PICK : 0;   /* NanoEmu has no touch: take a fixed game */
#endif
    static char det[MAXG][16];
    const char *list[MAXG], *dl[MAXG];
    for (int r = 0; r < count; ++r) {
        char *d = det[r];
        memcpy(d, color[r] ? "Color  " : "", color[r] ? 7 : 0);
        ui_size_text(sizes[r], d + (color[r] ? 7 : 0));
        list[r] = names[r]; dl[r] = d;
    }
    int r = ui_menu("Game Boy", list, dl, count);
    return r < 0 ? -2 : r;
}

/* ---------- battery saves (only when the save file exists) ---------- */
static int save_ok;
static uint32_t save_writes, save_fails;
static void save_now(void) {
    size_t n; uint8_t *ram = gb_core_ram(&n);
    if (!save_ok || !gb_core_ram_dirty() || n > NANO_FS_SAVE_MAX) return;
    if (nano_fs_save_store(ram, (uint32_t)n) == 0) { gb_core_ram_clean(); ++save_writes; }
    else { ++save_fails; save_ok = 0; }
}

int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_GB);
    gk_init(api, "Game Boy", audio_pause);
    pads_init();
    text("NANOOS GAMEBOY build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nGB FAIL init\n"); publish(); return 1; }
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nGB FAIL mount\n"); publish(); ui_message("Game Boy", "Disk not readable", "Home: back to NanoOS"); return 1; }

    int count = gk_arcade() ? arcade_game() : scan();
    if (!count && gk_arcade()) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return 0; }
    if (!count) {
        text("\nGB FAIL no cartridges found\n"); publish();
        ui_message("Game Boy", "No games found", "Put games in /Data/GameBoy/Games/NN/cart.bin");
        for (;;) { nano_input_t in; nano_app_poll_input(&in); if (in.home_pressed) return 0; A->delay_us(20000); }
    }
    int slot = pick(count);
    if (slot < 0) { text("\nGB quit at picker\n"); publish(); return 0; }
    if (gk_status_screens()) ui_message("Game Boy", names[slot], "Loading...");
    text("\nCART "); text(paths[slot]); text(" "); text(names[slot]); text(" size "); word(sizes[slot]);
    publish();
    if (sizes[slot] < 0x8000 || sizes[slot] > 8u * 1024 * 1024) { text("\nGB FAIL size\n"); publish(); return 1; }
    uint32_t t0 = A->usec();
    uint8_t *rom = malloc(sizes[slot]);
    if (!rom) { text("\nGB FAIL no memory\n"); publish(); ui_message("Game Boy", "Not enough memory", names[slot]); return 1; }
    nano_file_t *f = nano_fs_open(paths[slot]);
    uint32_t done = 0;
    while (f && done < sizes[slot]) {
        uint32_t n = sizes[slot] - done > 0x40000u ? 0x40000u : sizes[slot] - done;
        int got = nano_fs_pread(f, done, rom + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    if (f) nano_fs_close(f);
    text("\nREAD us "); word(A->usec() - t0); word(done);
    if (done != sizes[slot]) { text("\nGB FAIL read\n"); publish(); return 1; }
    const char *err = gb_core_start(rom, sizes[slot]);
    if (err) {
        text("\nGB FAIL "); text(err); text("\n"); publish();
        ui_message("Game Boy", err, "Home: back to NanoOS");
        for (;;) { nano_input_t in; nano_app_poll_input(&in); if (in.home_pressed) return 1; A->delay_us(20000); }
    }
    text(gb_core_is_color() ? "\nMODE CGB" : "\nMODE DMG");

    /* battery RAM: save_path(), keyed by the header (title, checksums) */
    size_t ram_n; uint8_t *ram = gb_core_ram(&ram_n);
    char sp[264];
    if (gb_core_has_battery() && ram_n <= NANO_FS_SAVE_MAX && save_path(sp, sizeof sp, slot)) {
        uint32_t id = 2166136261u;
        for (unsigned i = 0x134; i < 0x150; ++i) id = (id ^ rom[i]) * 16777619u;
        id |= 1u;
        int orc = nano_fs_save_open(sp, id, (uint32_t)ram_n);
        text("\nSAVE open "); word((uint32_t)orc);
        if (orc >= 0) {
            save_ok = 1;
            uint32_t len = 0;
            if (orc == 0 && nano_fs_save_load(ram, (uint32_t)ram_n, &len) == 0 && len == ram_n) text("loaded ");
            gb_core_ram_clean();
        }
    }
    publish();

    scale_tables();
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0, faults = 0;
    uint32_t next = A->usec(), started = next, last_dirty = 0, last_save = next;
    int was_dirty = 0;
    uint32_t redraw = 0;
    ui_meter_t meter = {0};
    for (;;) {
        nano_input_t in;
        nano_app_poll_input(&in);
        if (in.home_pressed) break;
        int n = 0, menu = 0;
        unsigned keys = touch_keys(&n, &menu);
        if (menu) {
            uint32_t p0 = A->usec();
            if (gk_menu() == GK_EXIT) break;
            uint32_t away = A->usec() - p0;
            started += away; last_save += away; last_dirty += away; next = A->usec();   /* the pause is not play time */
            meter = (ui_meter_t){0}; redraw = 3;
            continue;
        }
#ifdef NANO_EMU_FILES_ADDR
        /* NanoEmu has no touch: tap START, then A, now and then to get past title screens */
        { unsigned ph = frames % 240u;
          if (frames >= 240u && ph < 8u) keys |= (frames / 240u) % 2u ? GB_A : GB_START; held = keys; }
#endif
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
        uint32_t a = A->usec();
        faults |= gb_core_frame(keys);
        uint32_t b = A->usec();
        audio_pump();
        wait_ready();
        uint32_t c = A->usec();
        uint32_t *fb = A->lcd_back();
        if (frames < 3 || (redraw && !gk_portrait())) for (unsigned i = 0; i < 240u * 432u; ++i) fb[i] = 0xff000000u;
        if (redraw) --redraw;
        if (gk_portrait()) gk_blit_p32(fb, gb_core_pixels(), GB_H, 1, GB_W, GB_H, 0, PIC_P);
        else blit(fb, gb_core_pixels());
        draw_controls(fb);
        ui_meter(&meter, A->usec(), frames, frames, 5973u);
        gk_hud_frames(fb, frames + 1, frames + 1, 5973u);   /* every frame is run and shown */
        present();
        uint32_t d = A->usec();
        uint32_t emu = b - a;
        emu_sum += emu; if (emu > emu_max) emu_max = emu;
        blit_sum += d - c;
        ++frames;
        /* autosave: cartridge RAM changed, then stayed quiet for 2 s (at most every 20 s) */
        if (save_ok) {
            int dirty = gb_core_ram_dirty();
            if (dirty && !was_dirty) last_dirty = d;
            was_dirty = dirty;
            if (dirty && d - last_dirty > 2000000u && d - last_save > 20000000u) { save_now(); last_save = A->usec(); was_dirty = 0; next = A->usec(); }
        }
        next += GB_PERIOD_US;
        int32_t slack = (int32_t)(next - A->usec());
        if (slack > 0) { while ((int32_t)(next - A->usec()) > 0) { A->lcd_service(); nano_app_audio_service(); } }
        else { ++late; if (slack < -(int32_t)(4 * GB_PERIOD_US)) next = A->usec(); }
        if (frames == 60 || frames % 1800 == 0) {
            unsigned keep = used;
            text("\nRUN frames "); word(frames); text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(blit_sum / frames); text("late "); word(late); text("fault "); word(faults);
            publish();
            used = keep;
        }
    }
    nano_app_audio_stop();
    save_now();
    uint32_t secs = (A->usec() - started) / 1000000u;
    text("\nRUN frames "); word(frames); text("secs "); word(secs);
    if (frames) { text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max); text("blit_avg "); word(blit_sum / frames); }
    text("late "); word(late); text("touch_max "); word(touches_max); text("fault "); word(faults);
    text("\nSAVE writes/fails "); word(save_writes); word(save_fails);
    text("\nAUDIO ok/rate/resyncs "); word(audio_ok); word(audio_rate); word(audio_resyncs);
    text(frames >= 60 ? "\nGB PASS\n" : "\nGB FAIL run\n");
    publish();
    return 0;
}
