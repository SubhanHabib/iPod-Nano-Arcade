/* PicoDrive (Cyclone 68000 + DrZ80) as a second Arcade Genesis entry.
   Mirrors the Gwenesis entry: same ROM library, touch layout and timing log. */
#include "display.h"
#include "../video.h"
#include "../library.h"
#include "../battery.h"
#include "../audio/audio.h"
#include "hb_heap.h"
#include "hb_raw_surface.h"
#include "hb_sdk.h"
#include <string.h>
#include <pico/pico_int.h>

extern const uint8_t pong_rom[], pong_end[];
static bool running, wait_release;
static int surface_w, surface_h;
static uint32_t next_frame, last_save_attempt;
static uint8_t pending, *rom, *save_record;
static uint16_t screen[240 * 320] __attribute__((aligned(8)));
static int16_t sound[2 * 1024] __attribute__((aligned(8)));
static int view_top, view_lines = 224, view_left, view_width = 320;

/* ---- PicoDrive platform hooks ------------------------------------------ */
/* Every allocation is a separate SDK heap block with a size header, listed so
   Home can release everything even if the core never frees it. */
typedef struct Block { struct Block *next; size_t size; uint32_t pad[2]; } Block;
static Block *blocks;
void *malloc(size_t n) {
    Block *b = hb_os_alloc(sizeof(Block) + n);
    if (!b) return NULL;
    b->size = n;
    b->next = blocks;
    blocks = b;
    return b + 1;
}
void free(void *p) {
    if (!p) return;
    Block *b = (Block *)p - 1;
    for (Block **link = &blocks; *link; link = &(*link)->next)
        if (*link == b) { *link = b->next; hb_os_free(b); return; }
}
void *calloc(size_t count, size_t size) {
    size_t n = count * size;
    if (size && n / size != count) return NULL;
    void *p = malloc(n);
    return p ? memset(p, 0, n) : NULL;
}
void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    size_t old = ((Block *)p - 1)->size;
    if (n <= old) return p;
    void *q = malloc(n);
    if (q) { memcpy(q, p, old); free(p); }
    return q;
}
static void free_all(void) {
    while (blocks) { Block *b = blocks; blocks = b->next; hb_os_free(b); }
}
void *plat_mmap(unsigned long addr, size_t size, int need_exec, int is_fixed) {
    (void)addr; (void)need_exec; (void)is_fixed;
    return calloc(1, size);
}
void *plat_mremap(void *ptr, size_t oldsize, size_t newsize) {
    void *p = realloc(ptr, newsize);
    if (p && newsize > oldsize) memset((uint8_t *)p + oldsize, 0, newsize - oldsize);
    return p;
}
void plat_munmap(void *ptr, size_t size) { (void)size; free(ptr); }
void *plat_mem_get_for_drc(size_t size) { (void)size; return NULL; }
int plat_mem_set_exec(void *ptr, size_t size) { (void)ptr; (void)size; return 0; }
void lprintf(const char *fmt, ...) { (void)fmt; }
void emu_video_mode_change(int start_line, int line_count, int start_col, int col_count) {
    view_top = start_line;
    view_lines = line_count > 240 ? 240 : line_count;
    view_left = start_col;
    view_width = col_count > 320 ? 320 : col_count;
    PicoDrawSetOutBuf(screen, 320 * 2);
}
void emu_32x_startup(void) {}
static void write_sound(int bytes) { nano_audio_samples(PicoIn.sndOut, (unsigned)bytes / 4, PicoIn.sndRate); }
/* The freestanding NanoApp has one emulation thread. */
int *__errno(void) { static int value; return &value; }

/* ---- Timing log, same fields as the Gwenesis entry ---------------------- */
typedef struct { uint32_t start, draws, skips, drawn_us, skipped_us, controls_us, callbacks; } Perf;
static Perf perf;
static bool boot_sample, play_sample;
static uint32_t direction_frames;
static unsigned add_number(char *out, const char *key, uint32_t value) {
    unsigned n = 0;
    while (*key) out[n++] = *key++;
    unsigned begin = n;
    do { out[n++] = '0' + value % 10; value /= 10; } while (value);
    for (unsigned end = n - 1; begin < end; ++begin, --end) { char c = out[begin]; out[begin] = out[end]; out[end] = c; }
    out[n++] = '\n';
    return n;
}
static void save_sample(const char *path, uint32_t now) {
    char text[256];
    unsigned n = add_number(text, "elapsed_us=", now - perf.start);
    n += add_number(text + n, "callbacks=", perf.callbacks);
    n += add_number(text + n, "rendered_frames=", perf.draws);
    n += add_number(text + n, "logic_only_frames=", perf.skips);
    n += add_number(text + n, "core_and_game_drawing_us=", perf.drawn_us);
    n += add_number(text + n, "logic_only_us=", perf.skipped_us);
    n += add_number(text + n, "controls_us=", perf.controls_us);
    hb_fs_write(path, text, n);
}

/* ---- Cartridge and battery --------------------------------------------- */
static int close_core(void) {
    if (save_record && Pico.sv.changed && nano_battery_write()) Pico.sv.changed = 0;
    if (running) PicoExit();
    running = false;
    rom = save_record = NULL;
    free_all();
    return 1;
}
static const char *load_rom(size_t *size) {
    const char *path = nano_library_cart("/Data/Genesis/Game.md");
    bool external = hb_fs_exists(path);
    if (!external && nano_library_cart(NULL)) return "Missing library cartridge";
    *size = external ? hb_fs_size(path) : (size_t)(pong_end - pong_rom);
    if (*size < 0x200 || *size > 8 * 1024 * 1024) return "Cartridge size unsupported";
    // Same allocation rule as PicoCartAlloc: a power of two, 512 KB aligned, with padding.
    size_t capacity = 1;
    while (capacity < *size) capacity <<= 1;
    capacity = (capacity + 0x7ffff) & ~(size_t)0x7ffff;
    if (capacity - *size < 4) capacity += 4;
    if (!(rom = plat_mmap(0, capacity, 0, 0))) return "Not enough cartridge memory";
    if (external ? hb_fs_read_chunked(path, rom, *size) != *size : !memcpy(rom, pong_rom, *size))
        return "Could not read cartridge";
    nano_battery_identify(rom, *size);
    Byteswap(rom, rom, *size);
    return NULL;
}
static void open_save(void) {
    size_t bytes = Pico.sv.data && (Pico.sv.flags & SRF_ENABLED) ? Pico.sv.size : 0;
    if (!bytes || (nano_video && nano_video->test_mode == ARCADE_TEST_LIBRARY)) return;
    size_t record_bytes = (bytes + 8 + 3) & ~(size_t)3;
    if (!(save_record = malloc(record_bytes))) return;
    nano_battery_open(Pico.sv.data, bytes, save_record, record_bytes);
    Pico.sv.changed = 0;
}
static void start_game(void) {
    nano_display(hb_raw_fb(), surface_w, surface_h, true);
    close_core();
    size_t size;
    PicoIn.opt = POPT_EN_STEREO | POPT_EN_FM | POPT_EN_PSG | POPT_EN_Z80 | POPT_ACC_SPRITES |
                 POPT_DIS_32C_BORDER | POPT_EN_FM_DAC;
    PicoIn.autoRgnOrder = 0x184; // US, EU, JP
    PicoInit();
    running = true; // PicoExit is now owed on Home.
    hb_shared->prepare_unload = close_core;
    const char *error = load_rom(&size);
    if (!error && PicoCartInsert(rom, size, NULL)) error = "Cartridge not recognised";
    if (error) {
        close_core();
        nano_message("CARTRIDGE", error);
        return;
    }
    PicoSetInputDevice(0, PICO_INPUT_PAD_3BTN);
    PicoSetInputDevice(1, PICO_INPUT_NOTHING);
    PicoDrawSetOutFormat(PDF_RGB555, 0);
    PicoDrawSetOutBuf(screen, 320 * 2);
    PicoLoopPrepare();
    PicoIn.sndRate = YM2612_NATIVE_RATE();
    PicoIn.sndOut = sound;
    PicoIn.writeSound = write_sound;
    PsndRerate(0);
    open_save();
    next_frame = last_save_attempt = perf.start = hb_time_uptime_us();
    nano_controls(0);
}

/* ---- Surface callbacks ------------------------------------------------- */
void hb_raw_init(int w, int h) {
    if (!hb_raw_fb() && !nano_video) return;
    surface_w = w;
    surface_h = h;
    if (w < 200 || w > 240 || h < 350 || h > 432) return;
    if (!nano_library_open("Genesis")) start_game();
}
static void emulate(uint8_t keys, bool draw) {
    PicoIn.pad[0] = keys;
    PicoIn.skipFrame = !draw;
    PicoFrame();
}
void hb_raw_frame(const hb_spoint_t *touch) {
    if (nano_library_waiting()) {
        if (nano_library_touch(touch)) { start_game(); wait_release = true; }
        return;
    }
    if (!running) return;
    Point points[HB_MAX_FINGERS + 1];
    int count = 0;
    if (touch->down) points[count++] = (Point){touch->x, touch->y};
    const hb_touch_snap_t *snap = &hb_shared->touch_snap;
    if (snap->magic == HB_TOUCH_SNAP_MAGIC) {
        for (int i = 1; i < HB_MAX_FINGERS; ++i) {
            int status = snap->finger[i][1];
            if (status == 0 || status == 2) points[count++] = (Point){snap->finger[i][2], snap->finger[i][3]};
        }
    } else {
        hb_touch_t slots[HB_MAX_FINGERS];
        hb_touch_drain_all();
        int n = hb_touch_poll_multi(slots);
        for (int i = 0; i < n; ++i)
            if (slots[i].touch_id && (slots[i].status == 0 || slots[i].status == 2))
                points[count++] = (Point){slots[i].x, slots[i].y};
    }
    bool turn = false;
    uint8_t keys = nano_input(points, count, &turn);
    if (wait_release && count == 0) wait_release = false;
    if (turn && !wait_release) {
        nano_display(hb_raw_fb(), surface_w, surface_h, !nano_landscape());
        wait_release = true;
        pending = 0;
    }
    if (wait_release) keys = 0;
    pending |= keys;
    uint32_t now = hb_time_uptime_us();
    ++perf.callbacks;
    if ((int32_t)(now - next_frame) < 0) return;
    uint32_t period = Pico.m.pal ? 20000 : 16667;
    if (now - next_frame > 3 * period) next_frame = now - 3 * period;
    bool bench = nano_video && nano_video->benchmark_pad;
    uint32_t stage = now;
    while (now - next_frame >= period) {
        emulate(bench ? nano_video->benchmark_pad() : pending, false);
        ++perf.skips;
        pending = keys;
        next_frame += period;
    }
    uint32_t after_logic = hb_time_uptime_us();
    perf.skipped_us += after_logic - stage;
    if (bench) pending = nano_video->benchmark_pad();
    emulate(pending, true);
    nano_present(screen + view_top * 320 + view_left, view_width, view_lines, 320);
    ++perf.draws;
    pending = 0;
    next_frame += period;
    uint32_t after_draw = hb_time_uptime_us();
    perf.drawn_us += after_draw - after_logic;
    nano_controls(keys);
    uint32_t end = hb_time_uptime_us();
    if (save_record && Pico.sv.changed && end - last_save_attempt >= 1000000u) {
        if (nano_battery_write()) Pico.sv.changed = 0;
        last_save_attempt = end;
    }
    perf.controls_us += end - after_draw;
    if (keys & (GEN_RIGHT | GEN_LEFT)) ++direction_frames;
    if ((!boot_sample || !play_sample) && end - perf.start >= 4000000u) {
        if (!boot_sample) {
            save_sample("/Data/Genesis/picodrive-timing-start.txt", end);
            boot_sample = true;
        } else if (direction_frames >= 12) {
            save_sample("/Data/Genesis/picodrive-timing-play.txt", end);
            play_sample = true;
        }
        perf = (Perf){.start = hb_time_uptime_us()};
        direction_frames = 0;
    }
}
