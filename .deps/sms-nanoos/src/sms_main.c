/* Master System / Game Gear (PicoDrive) on NanoOS: a cartridge picker, then the game scaled
 * to the full 240-line height in landscape with touch controls over it. Home quits back to
 * NanoOS. Built twice: plain = "NanoOS Master System" (/Data/MasterSystem), -DNANO_GG =
 * "NanoOS Game Gear" (/Data/GameGear). A report goes to the RAM mirrors (exported by the
 * next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include "sms_core.h"
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */
#include "saves.h"

#ifdef NANO_GG
#define SYS_NAME "Game Gear"
#define DATA "/Data/GameGear"
#define IS_GG 1
#define START_LABEL "START"
#else
#define SYS_NAME "Master System"
#define DATA "/Data/MasterSystem"
#define IS_GG 0
#define START_LABEL "PAUSE"
#endif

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

/* ---------- picture: nearest-neighbour scale to 240 lines, aspect kept ---------- */
static int sv[4] = {-1, -1, -1, -1};          /* the view the tables were made for */
static int ox, ow;                            /* output left and width on the 432 screen */
static uint16_t ymap[240];                    /* output row -> source row (absolute, pitch 320) */
static uint16_t xmap[432];                    /* output column - ox -> source column (absolute) */
static uint32_t col[240] __attribute__((aligned(32)));   /* one converted column, cached */
static const uint16_t *pic;
static inline uint32_t argb(uint32_t p) {
    uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
    return 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
}
static void scale_tables(const int v[4]) {
    memcpy(sv, v, sizeof sv);
    int w = v[2] > 0 ? v[2] : 1, h = v[3] > 0 ? v[3] : 1;
    ow = (w * 240 + h / 2) / h;
    if (ow > 432) ow = 432;
    ox = (432 - ow) / 2;
    for (int y = 0; y < 240; ++y) ymap[y] = (uint16_t)(v[1] + y * h / 240);
    for (int x = 0; x < ow; ++x) xmap[x] = (uint16_t)(v[0] + x * w / ow);
}
/* The frame buffer is uncached: build each source column once in cached RAM, then write it
 * to the one or two screen columns it covers, each in memory order. */
static void blit(uint32_t *fb, const uint16_t *src) {
    int last = -1;
    for (int x = 0; x < ow; ++x) {
        int sx = xmap[x];
        if (sx != last) {
            last = sx;
            const uint16_t *s = src + sx;
            for (int y = 0; y < 240; ++y) col[y] = argb(s[ymap[y] * 320]);
        }
        uint32_t *o = fb + (ox + x) * 240 + 239;
        for (int y = 0; y < 240; ++y) *o-- = col[y];
    }
}
static uint32_t pad_base(int x, int y) {
    if ((unsigned)(x - ox) >= (unsigned)ow || (unsigned)y >= 240u) return 0xff000000u;
    return argb(pic[ymap[y] * 320 + xmap[x - ox]]);
}

/* ---------- controls (gk.land; gk.port under the picture, 240 wide at the top) ---------- */
#define PIC_P (IS_GG ? 216 : 180)   /* portrait: Game Gear 160x144 -> 240x216, Master System 256x192 -> 240x180 */
static unsigned held;
static void draw_controls(uint32_t *fb) { gk_controls(fb, held, pad_base); }
static void pads_init(void) {
    ap_layout_sms(&gk.land, SMS_UP, SMS_DOWN, SMS_LEFT, SMS_RIGHT, SMS_1, SMS_2, SMS_START, START_LABEL);
    ap_layout_sms_portrait(&gk.port, PIC_P, SMS_UP, SMS_DOWN, SMS_LEFT, SMS_RIGHT, SMS_1, SMS_2, SMS_START, START_LABEL);
    gk_set_portrait_picture(0, PIC_P);
}
static unsigned touch_keys(int *n_out, int *menu) {
    held = gk_touch(n_out, menu);
    return held;
}
static void blit_portrait(uint32_t *fb, const uint16_t *src, const int v[4]) {
    int w = v[2] > 0 ? v[2] : 1, h = v[3] > 0 ? v[3] : 1, rows = h * 240 / w;
    if (rows > PIC_P) rows = PIC_P;
    if (rows < 1) rows = 1;
    gk_set_portrait_picture((PIC_P - rows) / 2, rows);
    gk_blit_pscaled(fb, src + v[1] * 320 + v[0], 320, (unsigned)w, (unsigned)h, (PIC_P - rows) / 2, (unsigned)rows);
}

/* ---------- audio: the Genesis app's ring ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static int16_t drain[2 * 2048];
static uint32_t wpos, audio_ok, audio_rate, audio_resyncs;
static void audio_pump(void) {
    unsigned rate = 0, got = sms_core_audio(drain, 2048, &rate);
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

/* ---------- picker ----------
 * Games: DATA/Games/NN/cart.bin (NN = 00..15, named by line NN+1 of DATA/library.txt), then
 * every .sms / .gg / .sg file in DATA and its subfolders (one level), named after the file. */
#define MAXG 40
#define NSLOT 16
static char paths[MAXG][256];
static char names[MAXG][44];
static uint32_t sizes[MAXG];
static unsigned ngames;
static char libnames[NSLOT][44];
static void library_names(void) {
    static char lib[1024];
    nano_file_t *f = nano_fs_open(DATA "/library.txt");
    if (!f) return;
    int n = nano_fs_pread(f, 0, lib, sizeof lib - 1);
    nano_fs_close(f);
    if (n <= 0) return;
    unsigned line = 0, k = 0;
    for (int i = 0; i < n && line < NSLOT; ++i) {
        char ch = lib[i];
        if (ch == '\n' || ch == '\r') { if (k) { libnames[line][k] = 0; ++line; k = 0; } continue; }
        if (k + 1 < sizeof libnames[0] && ch >= 32 && ch < 127) libnames[line][k++] = ch;
    }
    if (k && line < NSLOT) libnames[line][k] = 0;
}
static int is_rom(const char *n) {
    size_t k = strlen(n);
    const char *e = k > 3 && n[k - 3] == '.' ? n + k - 2 : k > 4 && n[k - 4] == '.' ? n + k - 3 : 0;
    if (!e) return 0;
    char x[4] = {0};
    for (unsigned i = 0; e[i] && i < 3; ++i) x[i] = (char)(e[i] | 32);
    return !strcmp(x, "sms") || !strcmp(x, "gg") || !strcmp(x, "sg");
}
struct scan { char folder[120]; char found[MAXG][100]; uint8_t dir[MAXG]; unsigned n; };
static int scan_one(void *arg, const char *name, int is_dir) {   /* listing callbacks may not open files */
    struct scan *sc = (struct scan *)arg;
    if (sc->n >= MAXG || strlen(name) >= sizeof sc->found[0]) return 0;
    if (!is_dir && !is_rom(name)) return 0;
    if (is_dir && !strcmp(name, "Games")) return 0;
    for (unsigned i = 0; i < sc->n; ++i) if (!strcmp(sc->found[i], name)) return 0;   /* NanoEmu lists a folder once per file */
    memcpy(sc->found[sc->n], name, strlen(name) + 1); sc->dir[sc->n++] = is_dir != 0;
    return 0;
}
static void add_file(const char *folder, const char *file) {
    size_t a = strlen(folder), b = strlen(file);
    if (ngames >= MAXG || a + 1 + b + 1 > sizeof paths[0]) return;
    memcpy(paths[ngames], folder, a); paths[ngames][a] = '/'; memcpy(paths[ngames] + a + 1, file, b + 1);
    /* menu name: the file name without the extension and without trailing "(World)" style tags */
    size_t k = (size_t)(strrchr(file, '.') - file);
    for (size_t i = 1; i < k; ++i) if (file[i] == '(' && file[i - 1] == ' ') { k = i - 1; break; }
    if (k > sizeof names[0] - 1) k = sizeof names[0] - 1;
    memcpy(names[ngames], file, k); names[ngames][k] = 0;
    ++ngames;
}
static void scan_files(void) {
    static struct scan top, sub;
    memcpy(top.folder, DATA, sizeof DATA); top.n = 0;
    if (nano_fs_list(top.folder, scan_one, &top) != 0) return;
    for (unsigned i = 0; i < top.n; ++i) if (!top.dir[i]) add_file(top.folder, top.found[i]);
    for (unsigned i = 0; i < top.n; ++i) {
        if (!top.dir[i]) continue;
        size_t a = strlen(top.folder), b = strlen(top.found[i]);
        if (a + 1 + b + 1 > sizeof sub.folder) continue;
        memcpy(sub.folder, top.folder, a); sub.folder[a] = '/'; memcpy(sub.folder + a + 1, top.found[i], b + 1);
        sub.n = 0;
        if (nano_fs_list(sub.folder, scan_one, &sub) != 0) continue;
        for (unsigned j = 0; j < sub.n; ++j) if (!sub.dir[j]) add_file(sub.folder, sub.found[j]);
    }
}
static int pick(void) {
    if (gk_arcade()) {   /* Arcade chose the game: open exactly that file, no list */
        nano_file_t *f = nano_fs_open(gk_arcade());
        if (!f) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; }
        unsigned n = 0; for (const char *p = gk_arcade(); p[n] && n + 1 < sizeof paths[0]; ++n) paths[0][n] = p[n];
        paths[0][n] = 0;
        sizes[0] = (uint32_t)nano_fs_size(f);
        nano_fs_close(f);
        { unsigned k = 0; for (; gk.L->title[k] && k < sizeof gk.L->title && k + 1 < sizeof names[0]; ++k) names[0][k] = gk.L->title[k]; names[0][k] = 0; }
        ngames = 1;
        return 0;
    }
    library_names();
    for (unsigned i = 0; i < NSLOT && ngames < MAXG; ++i) {
        char p[64] = DATA "/Games/00/cart.bin";
        p[sizeof DATA + 6] = (char)('0' + i / 10); p[sizeof DATA + 7] = (char)('0' + i % 10);
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        nano_fs_close(f);
        memcpy(paths[ngames], p, strlen(p) + 1);
        if (libnames[i][0]) memcpy(names[ngames], libnames[i], sizeof names[0]);
        else { memcpy(names[ngames], "Game 00", 8); names[ngames][5] = p[sizeof DATA + 6]; names[ngames][6] = p[sizeof DATA + 7]; }
        ++ngames;
    }
    scan_files();
    if (!ngames) return -1;
    static char size_txt[MAXG][12];
    const char *list[MAXG], *det[MAXG];
    for (unsigned r = 0; r < ngames; ++r) {
        nano_file_t *f = nano_fs_open(paths[r]);
        sizes[r] = f ? (uint32_t)nano_fs_size(f) : 0;
        if (f) nano_fs_close(f);
        list[r] = names[r]; ui_size_text(sizes[r], size_txt[r]); det[r] = size_txt[r];
    }
#ifdef NANO_EMU_FILES_ADDR
#ifndef EMU_PICK
#define EMU_PICK 0
#endif
    return EMU_PICK < (int)ngames ? EMU_PICK : 0;   /* NanoEmu: no touch input */
#endif
    int r = ui_menu(SYS_NAME, list, det, (int)ngames);
    return r < 0 ? -2 : r;
}

#ifdef NANO_EMU_FILES_ADDR
/* NanoEmu has no touch: tap Start (and button 1) now and then to get past title screens,
 * then hold right. */
static unsigned emu_keys(uint32_t frame) {
    if (frame < 2400u) {
        unsigned ph = frame % 150u;
        if (ph < 8u) return SMS_START;
        if (ph >= 75u && ph < 83u) return SMS_1;
        return 0;
    }
    return SMS_RIGHT | ((frame / 40u) % 3u == 0 ? SMS_1 : 0);
}
#endif

/* the cartridge's battery memory */
static uint8_t *save_region(uint32_t loaded, uint32_t *size) { (void)loaded; return sms_core_save(size); }
int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_GENESIS);
    gk_init(api, SYS_NAME, audio_pause);
    pads_init();
    text("NANOOS " SYS_NAME " build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nSMS FAIL init\n"); publish(); return 1; }
    if (gk_status_screens()) ui_message(SYS_NAME, "Starting", "Opening disk...");
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nSMS FAIL mount\n"); publish(); ui_message("Could not open the disk", SYS_NAME, "Press Home"); return 1; }

    int slot = pick();
    if (slot < 0) {
        text(slot == -1 ? "\nSMS FAIL no cartridges found\n" : "\nSMS quit at picker\n"); publish();
        if (slot == -1) {
            ui_message(SYS_NAME, "No games found in " DATA, "Press Home");
            for (;;) { nano_input_t in; nano_app_poll_input(&in); if (in.home_pressed) break; A->lcd_service(); }
        }
        return 0;
    }
    if (gk_status_screens()) ui_message(SYS_NAME, names[slot], "Loading...");
    text("\nCART "); text(paths[slot]); text(" "); text(names[slot]); text(" size "); word(sizes[slot]);
    publish();
    if (sizes[slot] < 0x400 || sizes[slot] > 4u * 1024 * 1024) { text("\nSMS FAIL size\n"); publish(); return 1; }
    uint32_t t0 = A->usec();
    void *rom = sms_rom_buffer(sizes[slot]);
    if (!rom) { text("\nSMS FAIL no memory\n"); publish(); return 1; }
    nano_file_t *f = nano_fs_open(paths[slot]);
    uint32_t done = 0;
    while (f && done < sizes[slot]) {
        uint32_t n = sizes[slot] - done > 0x40000u ? 0x40000u : sizes[slot] - done;
        int got = nano_fs_pread(f, done, (uint8_t *)rom + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    if (f) nano_fs_close(f);
    text("\nREAD us "); word(A->usec() - t0); word(done);
    if (done != sizes[slot]) { text("\nSMS FAIL read\n"); publish(); return 1; }
    const char *err = sms_core_start(rom, sizes[slot], IS_GG);
    if (err) { text("\nSMS FAIL "); text(err); text("\n"); publish(); return 1; }
    text(sms_core_period() == 20000u ? "\nREGION PAL" : "\nREGION NTSC");
    publish();

    const uint32_t period = sms_core_period();
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0;
    uint32_t next = A->usec(), started = next;
    ui_meter_t meter = {0};
    uint32_t redraw = 0;   /* frames to repaint fully after the menu */
    int view[4];
    {   /* the save beside the game, by the name other emulators use */
        static char sp[NSV_PATH_MAX], sa[NSV_PATH_MAX];
        const char *alt[] = { gks_path(sa, paths[slot], ".sav") ? sa : 0, 0 };
        if (gks_path(sp, paths[slot], ".srm")) gks_add(sp, alt, save_region);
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
        keys |= emu_keys(frames); held = keys;
#endif
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
        uint32_t a = A->usec();
        sms_core_frame(keys);
        uint32_t b = A->usec();
        audio_pump();
        wait_ready();
        uint32_t c = A->usec();
        uint32_t *fb = A->lcd_back();
        pic = sms_core_pixels(view);
        int changed = memcmp(view, sv, sizeof sv) != 0;
        if (changed) scale_tables(view);
        if (frames < 2 || ((changed || redraw) && !gk_portrait())) for (unsigned i = 0; i < 240u * 432u; ++i) fb[i] = 0xff000000u;
        if (redraw) --redraw;
        if (gk_portrait()) blit_portrait(fb, pic, view);
        else {
            blit(fb, pic);
            ap_clear_outside(fb, ox, 0, ow, 240);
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
        if (frames == 60 || frames % 600 == 0) {
            unsigned keep = used;
            text("\nRUN frames "); word(frames); text("secs "); word((A->usec() - started) / 1000000u);
            text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max);
            text("blit_avg "); word(blit_sum / frames); text("late "); word(late);
            text("\nVIEW "); for (int i = 0; i < 4; ++i) word((uint32_t)view[i]);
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
    text(frames >= 60 ? "\nSMS PASS\n" : "\nSMS FAIL run\n");
    publish();
    return 0;
}
