/* PCSX-ReARMed <-> NanoOS host. Compiled with newlib headers; the host side
 * (ps1_main.c) only sees ps1_core.h. Replaces the Arcade bridge/arena/files:
 * no firmware slices, no stack switching, plain memory. The disc is the
 * chunked NANOCD01 layout (disc.idx + 0000.bin...), read through the host. */
#include "libretro.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <reent.h>
#include "dirent.h"
#include "nano-gl.h"
#include "../src/ps1_core.h"

/* ---------- memory the PCSX patches ask for ---------- */
static uint8_t main_ram[0x200000 + 4096] __attribute__((aligned(4096)));
static uint8_t sound_ram[512 * 1024 + 16] __attribute__((aligned(16)));
char Mcd2Data[128 * 1024];
const void *nano_native_table;
static uint32_t card_changes;
void nano_card_changed(void) { ++card_changes; }
int nano_slice_elapsed(void) { return 0; }   /* NanoOS: run whole frames */
void *nano_main_ram(void) { return main_ram; }
uint8_t *nano_sound_ram(void) { return memset(sound_ram, 0, sizeof(sound_ram)); }
/* VRAM lives in the game GPU arena (cached alias when the kernel maps one): the MBX
   renderer's gl2 runtime needs the 2 MB of bss it used to take (src/ps1_gpu.c). */
void *ps1_host_vram(void);
void *nano_vram_calloc(size_t count, size_t bytes) {
    if (!count || bytes > (2u * 1024u * 1024u + 4096u) / count) return NULL;
    return memset(ps1_host_vram(), 0, count * bytes);
}
void nano_vram_free(void *ptr) { (void)ptr; }

/* ---------- GL capture stays off ---------- */
static uint16_t picture[320 * 240] __attribute__((aligned(8)));
int nano_gl_mode;
struct nano_gl_frame nano_gl_frame;
void *nano_gl_buffer(void) { return picture; }
nano_gl_batch_t *nano_gl_batch_table(int shown) {
    return (nano_gl_batch_t *)((uint8_t *)ps1_host_vram() + 2u * 1024u * 1024u + 4096u) - (2 - shown) * NANO_GL_MAX_BATCHES;
}
uint32_t *nano_gl_scratch(void) {
    uintptr_t end = (uintptr_t)nano_gl_batch_table(0) & ~(uintptr_t)63;
    return (uint32_t *)end - 256 * 256;
}

/* ---------- newlib glue: its stdio allocates through the SDK heap ---------- */
void *malloc(size_t); void free(void *); void *calloc(size_t, size_t); void *realloc(void *, size_t);
void *_malloc_r(struct _reent *r, size_t n) { (void)r; return malloc(n); }
void _free_r(struct _reent *r, void *p) { (void)r; free(p); }
void *_calloc_r(struct _reent *r, size_t a, size_t b) { (void)r; return calloc(a, b); }
void *_realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return realloc(p, n); }
void *_sbrk(ptrdiff_t n) { (void)n; errno = ENOMEM; return (void *)-1; }
void _exit(int status) { (void)status; for (;;) {} }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
int _getpid(void) { return 1; }
int _gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    uint32_t t = ps1_host_usec();
    tv->tv_sec = t / 1000000; tv->tv_usec = t % 1000000;
    return 0;
}
DIR *opendir(const char *p) { (void)p; errno = ENOENT; return NULL; }
struct dirent *readdir(DIR *d) { (void)d; return NULL; }
int closedir(DIR *d) { (void)d; return 0; }

/* ---------- the disc ---------- */
#define DISC_SECTOR 2352u
#define DISC_CHUNK (256u * DISC_SECTOR)
#define MAX_CHUNKS 2048u
#define WINDOW (32u * DISC_SECTOR)
#define VIRTUAL "/ps1/Game.bin"
static struct { char magic[8]; uint32_t length, chunk; uint32_t crc[MAX_CHUNKS]; } index_file;
static char dir[200];
static uint8_t cache[WINDOW];
static uint32_t cached_plus_one, open_page_plus_one;
static void *open_page;
static uint32_t disc_windows, disc_us, disc_errors;
/* Each open file: the legacy chunked disc (f == NULL) or a real file on the iPod
   (a .cue, its .bin tracks, .sbi...). Reads go through one window cache keyed by
   the open's serial number, so sequential sector reads cost one NAND read per 32. */
#define NHANDLES 110   /* a cue may list up to 99 track files, each kept open */
static struct { bool open; uint32_t pos, size, serial; void *f; } handles[NHANDLES];
static uint32_t next_serial = 1, cached_serial;

static bool load_window(uint32_t pos) {
    uint32_t window = pos / WINDOW;
    if (cached_serial == 0 && cached_plus_one == window + 1) return true;
    uint32_t t = ps1_host_usec();
    cached_plus_one = 0;
    uint32_t page = pos / DISC_CHUNK, off = pos % DISC_CHUNK - (pos % DISC_CHUNK) % WINDOW;
    if (open_page_plus_one != page + 1) {
        if (open_page) ps1_host_close(open_page);
        open_page_plus_one = 0;
        char path[128];
        size_t n = strlen(dir);
        memcpy(path, dir, n);
        memcpy(path + n, "/0000.bin", 10);
        for (unsigned i = 0; i < 4; ++i) path[n + 1 + i] = "0123456789abcdef"[(page >> (12 - 4 * i)) & 15];
        open_page = ps1_host_open(path);
#ifdef NANO_EMU_ZERO_MISSING   /* NanoEmu: a chunk left out of the image reads as zeros (its open is logged) */
        if (!open_page) { ++disc_errors; memset(cache, 0, sizeof cache); cached_plus_one = window + 1; cached_serial = 0; return true; }
#endif
        if (!open_page) { ++disc_errors; errno = EIO; return false; }
        open_page_plus_one = page + 1;
    }
    uint32_t want = index_file.length - page * DISC_CHUNK;
    if (want > DISC_CHUNK) want = DISC_CHUNK;
    want = want - off < WINDOW ? want - off : WINDOW;
    if ((uint32_t)ps1_host_pread(open_page, off, cache, want) != want) { ++disc_errors; errno = EIO; return false; }
    cached_plus_one = window + 1; cached_serial = 0;
    ++disc_windows;
    disc_us += ps1_host_usec() - t;
    return true;
}
static bool load_file_window(int fd, uint32_t pos) {
    uint32_t window = pos / WINDOW;
    if (cached_serial == handles[fd].serial && cached_plus_one == window + 1) return true;
    uint32_t t = ps1_host_usec(), off = window * WINDOW;
    cached_plus_one = 0;
    uint32_t want = handles[fd].size - off < WINDOW ? handles[fd].size - off : WINDOW;
    if ((uint32_t)ps1_host_pread(handles[fd].f, off, cache, want) != want) { ++disc_errors; errno = EIO; return false; }
    cached_plus_one = window + 1; cached_serial = handles[fd].serial;
    ++disc_windows;
    disc_us += ps1_host_usec() - t;
    return true;
}
static bool virtual_disc(const char *p) { return !strcmp(p, VIRTUAL); }
int _open(const char *path, int flags, ...) {
    if (flags & O_ACCMODE) { errno = EROFS; return -1; }
    void *f = NULL; uint32_t size = index_file.length;
    if (!virtual_disc(path)) {
        if (path[0] != '/' || !(f = ps1_host_open(path))) { errno = ENOENT; return -1; }
        size = ps1_host_size(f);
    }
    for (int i = 3; i < NHANDLES; i++)
        if (!handles[i].open) {
            handles[i].open = true; handles[i].pos = 0; handles[i].f = f; handles[i].size = size;
            handles[i].serial = f ? next_serial++ : 0;
            return i;
        }
    if (f) ps1_host_close(f);
    errno = EMFILE;
    return -1;
}
static bool valid(int fd) {
    if (fd >= 3 && fd < NHANDLES && handles[fd].open) return true;
    errno = EBADF;
    return false;
}
int _close(int fd) {
    if (!valid(fd)) return -1;
    if (handles[fd].f) {
        ps1_host_close(handles[fd].f);
        if (cached_serial == handles[fd].serial) cached_plus_one = 0;
    }
    handles[fd].open = false; handles[fd].f = NULL;
    return 0;
}
off_t _lseek(int fd, off_t delta, int mode) {
    if (!valid(fd)) return -1;
    int64_t start = mode == SEEK_SET ? 0 : mode == SEEK_CUR ? (int64_t)handles[fd].pos
                  : mode == SEEK_END ? (int64_t)handles[fd].size : -1;
    int64_t pos = start + delta;
    if (start < 0 || pos < 0 || pos > INT32_MAX) { errno = EINVAL; return -1; }
    return handles[fd].pos = (uint32_t)pos;
}
ssize_t _read(int fd, void *out, size_t n) {
    if (!valid(fd)) return -1;
    uint32_t pos = handles[fd].pos, size = handles[fd].size;
    if (pos >= size) return 0;
    if (n > size - pos) n = size - pos;
    size_t done = 0;
    while (done < n) {
        uint32_t offset = pos % WINDOW;
        if (!(handles[fd].f ? load_file_window(fd, pos) : load_window(pos))) return done ? (ssize_t)done : -1;
        size_t take = WINDOW - offset;
        if (take > n - done) take = n - done;
        memcpy((uint8_t *)out + done, cache + offset, take);
        done += take; pos += take;
        handles[fd].pos = pos;
    }
    return done;
}
static int file_stat(struct stat *s, uint32_t size) {
    memset(s, 0, sizeof(*s));
    s->st_mode = S_IFREG | 0444;
    s->st_size = size;
    return 0;
}
int _stat(const char *p, struct stat *s) {
    if (virtual_disc(p)) return file_stat(s, index_file.length);
    void *f = p[0] == '/' ? ps1_host_open(p) : NULL;
    if (!f) { errno = ENOENT; return -1; }
    uint32_t size = ps1_host_size(f);
    ps1_host_close(f);
    return file_stat(s, size);
}
int _fstat(int fd, struct stat *s) { return valid(fd) ? file_stat(s, handles[fd].size) : -1; }
int _isatty(int fd) { return fd >= 0 && fd <= 2; }
ssize_t _write(int fd, const void *p, size_t n) { (void)p; if (fd == 1 || fd == 2) return n; errno = EROFS; return -1; }

/* ---------- libretro frontend ---------- */
#include <stdarg.h>
#include <stdio.h>
/* the last core log lines, for the device log (ps1_core_diag) */
#define LOG_KEEP 10
static char log_keep[LOG_KEEP][96];
static unsigned log_kn;
static void logger(enum retro_log_level level, const char *format, ...) {
    char line[120]; va_list ap; va_start(ap, format); vsnprintf(line, sizeof line, format, ap); va_end(ap);
    (void)level; size_t n = strlen(line); while (n && line[n - 1] == '\n') line[--n] = 0;
    { char *k = log_keep[log_kn++ % LOG_KEEP]; size_t m = n < sizeof log_keep[0] - 1 ? n : sizeof log_keep[0] - 1; memcpy(k, line, m); k[m] = 0; }
    ps1_host_mark(line);
}
/* bare-metal abort would spin silently: say so in the report first */
void abort(void) { ps1_host_mark("ABORT"); for (;;) ; }
void __assert_func(const char *file, int line, const char *fn, const char *expr) {
    char m[120]; snprintf(m, sizeof m, "ASSERT %s:%d %s", file, line, expr); ps1_host_mark(m); (void)fn; for (;;) ; }
static bool has_picture;
static unsigned video_frames, keys, period;
static retro_audio_buffer_status_callback_t buff_status;
/* host lateness drives the core's auto frameskip (reported as an empty / full audio buffer) */
void ps1_core_behind(int behind) { if (buff_status) buff_status(true, behind ? 0u : 100u, behind != 0); }
static bool use_interp;   /* <disc>/interp exists: this disc runs on the interpreter */
static bool smc_file;     /* <disc>/smc exists (or NANO_SMC_STRICT_ALL): strict SMC checks */
static bool environment(unsigned cmd, void *value) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)value)->log = logger; return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)value = true; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(enum retro_pixel_format *)value == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK:
        buff_status = value ? ((const struct retro_audio_buffer_status_callback *)value)->callback : NULL; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)value = false; return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = value;
        if (!strcmp(v->key, "pcsx_rearmed_bios")) v->value = "HLE";
        else if (!strcmp(v->key, "pcsx_rearmed_memcard1")) v->value = "libretro";
        else if (!strcmp(v->key, "pcsx_rearmed_memcard2")) v->value = "none";
        else if (!strcmp(v->key, "pcsx_rearmed_scale_hires")) v->value = "enabled";
#ifdef NANO_DRC
        else if (!strcmp(v->key, "pcsx_rearmed_drc")) v->value = use_interp ? "disabled" : "enabled";
#else
        else if (!strcmp(v->key, "pcsx_rearmed_drc")) v->value = "disabled";
#endif
        else if (!strcmp(v->key, "pcsx_rearmed_frameskip")) v->value = "disabled";
        /* speed: skip drawing (not emulating) at most 1 frame in a row while the host is behind */
#ifdef PS1_FRAMESKIP_AUTO   /* A/B test: skip drawing 1 picture (never 2 in a row) while the host is behind, so the game keeps full speed */
        else if (!strcmp(v->key, "pcsx_rearmed_frameskip_type")) v->value = "auto";
#else
        else if (!strcmp(v->key, "pcsx_rearmed_frameskip_type")) v->value = "disabled";   /* v21: draw every picture the game makes */
#endif
        else if (!strcmp(v->key, "pcsx_rearmed_frameskip_threshold")) v->value = "50";
        else if (!strcmp(v->key, "pcsx_rearmed_frameskip_interval")) v->value = "1";
        else if (!strcmp(v->key, "pcsx_rearmed_gpu_unai_fast_lighting")) v->value = "enabled";
        /* PS1_UNAI_DITHER=0 (A/B test): unai stops dithering, like the MBX renderer (which never
           dithers), and draws faster (Crash in-level: ~45% of pixels skip the dither step, flat-lit
           walls/floors become unlit draws, same-colour quads become sprites). 1 = PS1 dithering (as before). */
#ifndef PS1_UNAI_DITHER
#define PS1_UNAI_DITHER 1
#endif
        else if (!strcmp(v->key, "pcsx_rearmed_dithering")) v->value = PS1_UNAI_DITHER ? "enabled" : "disabled";
        /* dynarec speed: skip GTE flag and unused-register work, CPU stall timing and icache
           emulation, PS1 CPU at the default 57%. Self-modifying-code checks stay ON: without them
           Gran Turismo jumps into nothing on its Notice screen ("Compile at bogus memory address").
           -DNANO_NO_SMC_CHECK brings the old hack back for testing.
           Since then: per-store checks cost a lot of CPU (Crash 15 -> 9-13 fps), so the dynarec skips
           them and instead drops all compiled code whenever the game flushes the PS1 instruction
           cache (BIOS FlushCache or its own cache-isolate routine), as real code loaders must.
           -DNANO_SMC_CHECK turns the per-store checks back on. */
#if defined(NANO_NO_SMC_CHECK) || (defined(NANO_DRC) && !defined(NANO_SMC_CHECK))
        else if (!strcmp(v->key, "pcsx_rearmed_nosmccheck")) v->value = "enabled";
#else
        else if (!strcmp(v->key, "pcsx_rearmed_nosmccheck")) v->value = "disabled";
#endif
#ifndef NANO_DRC_HACKS_OFF   /* testing: -DNANO_DRC_HACKS_OFF=7 turns off bit0 gteregsunneeded, bit1 nogteflags, bit2 nostalls */
#define NANO_DRC_HACKS_OFF 0
#endif
        else if (!strcmp(v->key, "pcsx_rearmed_gteregsunneeded")) v->value = NANO_DRC_HACKS_OFF & 1 ? "disabled" : "enabled";
        else if (!strcmp(v->key, "pcsx_rearmed_nogteflags")) v->value = NANO_DRC_HACKS_OFF & 2 ? "disabled" : "enabled";
        else if (!strcmp(v->key, "pcsx_rearmed_nostalls")) v->value = NANO_DRC_HACKS_OFF & 4 ? "disabled" : "enabled";
        else if (!strcmp(v->key, "pcsx_rearmed_icache_emulation")) v->value = "disabled";
        else if (!strcmp(v->key, "pcsx_rearmed_psxclock")) v->value = "57";   /* v21: back to default; 45 starved the game's own frame rate */
        else { v->value = NULL; return false; }
        return true;
    }
    default: return false;
    }
}
/* PS1_FAST_PICTURE_COPY=1: the picture copy below (153600 bytes a frame) as ldm/stm, 32 bytes a loop. The libc
   here is newlib-nano, whose memcpy is a byte loop: 920K instructions a frame in NanoEmu, about 6 a byte
   (tools/insncount); this is about 0.3. Same bytes. Off by default until timed on the iPod. */
#ifndef PS1_FAST_PICTURE_COPY
#define PS1_FAST_PICTURE_COPY 0
#endif
#if PS1_FAST_PICTURE_COPY
static void copy32(void *d, const void *s, size_t bytes) {   /* bytes: a multiple of 32; both 4-byte aligned */
    asm volatile("1: ldmia %1!, {r2-r9}\n\tstmia %0!, {r2-r9}\n\tsubs %2, %2, #32\n\tbne 1b"
                 : "+r"(d), "+r"(s), "+r"(bytes) : : "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "memory", "cc");
}
#define PICTURE_COPY(d, s, n) ((((uintptr_t)(d) | (uintptr_t)(s)) & 3u) == 0 && ((n) & 31u) == 0 ? copy32(d, s, n) : (void)memcpy(d, s, n))
#else
#define PICTURE_COPY(d, s, n) ((void)memcpy(d, s, n))
#endif
static void video(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!data || !w || !h || pitch < w * 2u) return;
    ++video_frames;
    if (w == 320 && h == 240 && pitch == 640) PICTURE_COPY(picture, data, sizeof(picture));
    else for (unsigned y = 0; y < 240; y++) {
        const uint16_t *row = (const uint16_t *)((const uint8_t *)data + (y * h / 240) * pitch);
        if (w == 320) PICTURE_COPY(picture + y * 320, row, 640);
        else for (unsigned x = 0; x < 320; x++) picture[y * 320 + x] = row[x * w / 320];
    }
    if (!has_picture)
        for (unsigned i = 0; i < 320 * 240; i += 7) if (picture[i]) { has_picture = true; break; }
}

/* ---------- device profile: time spent in the GPU, sound and CD (linker --wrap) ---------- */
static uint32_t prof[6];
/* off (Debug info off in the game menu): no timer reads, one flag test per wrapped call */
static int prof_on = 1;
void ps1_core_set_prof(int on) { prof_on = on; }
void ps1_core_prof(uint32_t out[6]) { memcpy(out, prof, sizeof prof); }
#define PROF_BEGIN uint32_t prof_t = prof_on ? ps1_host_usec() : 0u
#define PROF_END(i) do { if (prof_on) prof[i] += ps1_host_usec() - prof_t; } while (0)
int ps1gpu_cmd_list(uint32_t *, int, uint32_t *, int *, int *, int *);   /* src/ps1_gpu.c: MBX or unai */
int __wrap_renderer_do_cmd_list(uint32_t *l, int n, uint32_t *ex, int *a, int *b, int *c) {
    PROF_BEGIN; int r = ps1gpu_cmd_list(l, n, ex, a, b, c); PROF_END(0); return r; }
long __real_GPUdmaChain(uint32_t *, uint32_t, uint32_t *, int32_t *);
long __wrap_GPUdmaChain(uint32_t *r, uint32_t a, uint32_t *p, int32_t *q) { PROF_BEGIN; long v = __real_GPUdmaChain(r, a, p, q); PROF_END(1); return v; }
void __real_SPUasync(unsigned, unsigned);
void __wrap_SPUasync(unsigned c, unsigned f) { PROF_BEGIN; __real_SPUasync(c, f); PROF_END(2); }
/* DMA starts per channel, for the device log (MDEC in/out, GPU, CD, SPU, OT clear) */
static uint32_t dma_n[7];
void __real_psxDma3(uint32_t, uint32_t, uint32_t);
void __wrap_psxDma3(uint32_t a, uint32_t b, uint32_t c) { ++dma_n[3]; PROF_BEGIN; __real_psxDma3(a, b, c); PROF_END(3); }
#define DMA_WRAP(ch) void __real_psxDma##ch(uint32_t, uint32_t, uint32_t); \
    void __wrap_psxDma##ch(uint32_t a, uint32_t b, uint32_t c) { ++dma_n[ch]; __real_psxDma##ch(a, b, c); }
DMA_WRAP(0) DMA_WRAP(1) DMA_WRAP(2) DMA_WRAP(4) DMA_WRAP(6)
#undef DMA_WRAP
void __real_GPUwriteDataMem(uint32_t *, int);
void __wrap_GPUwriteDataMem(uint32_t *m, int n) { PROF_BEGIN; __real_GPUwriteDataMem(m, n); PROF_END(4); }
#define AUDIO_RING 8192u
static int16_t audio_ring[AUDIO_RING * 2];
static uint32_t audio_w, audio_r, audio_drops;
static size_t batch(const int16_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (audio_w - audio_r >= AUDIO_RING) { audio_drops += (uint32_t)(n - i); break; }
        uint32_t k = audio_w++ % AUDIO_RING;
        audio_ring[k * 2] = p[i * 2]; audio_ring[k * 2 + 1] = p[i * 2 + 1];
    }
    return n;
}
static void sample(int16_t a, int16_t b) { int16_t pair[2] = {a, b}; batch(pair, 1); }
unsigned ps1_core_audio(int16_t *out, unsigned max) {
    unsigned n = 0;
    while (n < max && audio_r != audio_w) {
        uint32_t k = audio_r++ % AUDIO_RING;
        out[n * 2] = audio_ring[k * 2]; out[n * 2 + 1] = audio_ring[k * 2 + 1];
        ++n;
    }
    return n;
}
static void poll(void) {}
/* DualShock (Arcade's Controller setting): an analogue pad whose left stick the host sets */
static int ds_on, ds_x, ds_y;
void ps1_core_set_dualshock(int on) { ds_on = on; }
void ps1_core_stick(int x, int y) { ds_x = x; ds_y = y; }
static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (device == RETRO_DEVICE_ANALOG)
        return ds_on && !port && index == RETRO_DEVICE_INDEX_ANALOG_LEFT
            ? (int16_t)(id == RETRO_DEVICE_ID_ANALOG_X ? ds_x : ds_y) : 0;
    static const unsigned map[16] = {
        [RETRO_DEVICE_ID_JOYPAD_UP] = PS_UP,         [RETRO_DEVICE_ID_JOYPAD_DOWN] = PS_DOWN,
        [RETRO_DEVICE_ID_JOYPAD_LEFT] = PS_LEFT,     [RETRO_DEVICE_ID_JOYPAD_RIGHT] = PS_RIGHT,
        [RETRO_DEVICE_ID_JOYPAD_B] = PS_CROSS,       [RETRO_DEVICE_ID_JOYPAD_Y] = PS_SQUARE,
        [RETRO_DEVICE_ID_JOYPAD_A] = PS_CIRCLE,      [RETRO_DEVICE_ID_JOYPAD_X] = PS_TRIANGLE,
        [RETRO_DEVICE_ID_JOYPAD_L] = PS_L1,          [RETRO_DEVICE_ID_JOYPAD_R] = PS_R1,
        [RETRO_DEVICE_ID_JOYPAD_L2] = PS_L2,         [RETRO_DEVICE_ID_JOYPAD_R2] = PS_R2,
        [RETRO_DEVICE_ID_JOYPAD_SELECT] = PS_SELECT, [RETRO_DEVICE_ID_JOYPAD_START] = PS_START};
    return !port && device == RETRO_DEVICE_JOYPAD && !index && id < 16 && (keys & map[id]);
}

static const char *load_game(const char *image);
const char *ps1_core_start(const char *disc_dir) {
    size_t n = strlen(disc_dir);
    if (n + 12 > sizeof dir) return "disc path too long";
    memcpy(dir, disc_dir, n + 1);
    char path[sizeof dir + 16];
    /* A .cue (with its .bin tracks beside it) is read as is: PCSX's own cue parser
       opens the tracks through _open above. "<name>.interp" next to it picks the
       interpreter for that game. */
    bool cue = n > 4 && dir[n - 4] == '.' && (dir[n - 3] | 32) == 'c' && (dir[n - 2] | 32) == 'u' && (dir[n - 1] | 32) == 'e';
    if (cue) memcpy(path, dir, n - 4), memcpy(path + n - 4, ".interp", 8);
    else memcpy(path, dir, n), memcpy(path + n, "/interp", 8);
    void *f = ps1_host_open(path);
    if (f) { ps1_host_close(f); use_interp = true; ps1_host_mark("core: interpreter (interp file)"); }
    /* "<name>.smc" / "<folder>/smc" beside the disc: strict self-modifying-code checks in the
       dynarec for this game, as Gran Turismo gets from the game list (database.c) */
    if (cue) memcpy(path + n - 4, ".smc", 5);
    else memcpy(path + n, "/smc", 5);
    f = ps1_host_open(path);
    if (f) { ps1_host_close(f); smc_file = true; ps1_host_mark("core: strict SMC checks (smc file)"); }
#ifdef NANO_DRC
    { extern int ndrc_smc_strict_force;
#ifdef NANO_SMC_STRICT_ALL   /* A/B build: strict SMC checks for every game */
      smc_file = true;
#endif
      ndrc_smc_strict_force = smc_file;
#ifdef NANO_SMC_STRICT_NONE  /* A/B build: no strict SMC checks, not even the game list */
      ndrc_smc_strict_force = -1;
#endif
    }
    /* A/B builds: -DNANO_GTE_EXACT=1 exact GTE results for every game, -1 for none
       (default 0: the game list, Gran Turismo) */
#ifndef NANO_GTE_EXACT
#define NANO_GTE_EXACT 0
#endif
    { extern int ndrc_gte_exact_force; ndrc_gte_exact_force = NANO_GTE_EXACT; }
#endif
    /* A/B builds: -DNANO_CDR_SEEK_LEGACY brings back the CD seek that can stay stuck
       (before the upstream "cdrom: fix seek getting stuck" port) */
#ifdef NANO_CDR_SEEK_LEGACY
    { extern int cdr_seek_legacy; cdr_seek_legacy = 1; ps1_host_mark("core: legacy CD seek (A/B)"); }
#endif
    if (cue) {
        f = ps1_host_open(dir);
        if (!f) return "cue file missing";
        ps1_host_close(f);
        index_file.length = 0;
        return load_game(dir);
    }
    memcpy(path, dir, n); memcpy(path + n, "/disc.idx", 10);
    f = ps1_host_open(path);
    if (!f) return "disc.idx missing";
    uint32_t size = ps1_host_size(f);
    bool read = size >= 20 && size <= sizeof index_file && (uint32_t)ps1_host_pread(f, 0, &index_file, size) == size;
    ps1_host_close(f);
    uint32_t len = index_file.length;
    if (!read || memcmp(index_file.magic, "NANOCD01", 8) || index_file.chunk != DISC_CHUNK || !len ||
        len > DISC_CHUNK * MAX_CHUNKS || len % DISC_SECTOR || size != 16 + 4 * ((len - 1) / DISC_CHUNK + 1))
        return "disc.idx invalid";
    return load_game(VIRTUAL);
}
static const char *load_game(const char *image) {
    struct retro_game_info game = {.path = image};
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample(sample);
    retro_set_audio_sample_batch(batch);
    retro_set_input_poll(poll);
    retro_set_input_state(input);
    ps1_host_mark("core: retro_init");
    retro_init();
    ps1_host_mark("core: retro_load_game");
    retro_set_controller_port_device(0, ds_on ? RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 1) /* PCSX dualshock */
                                               : RETRO_DEVICE_JOYPAD);
    if (!retro_load_game(&game)) return disc_errors ? "disc read failed" : "PCSX refused the disc";

    ps1_host_mark("core: loaded");
    period = retro_get_region() == RETRO_REGION_PAL ? 20000 : 16683;
    return NULL;
}
static uint32_t pc_ring[16], pc_rn;
void ps1_core_frame(unsigned pad) {
    static unsigned n; keys = pad;
    char m[48];
    if (n < 12) { snprintf(m, sizeof m, "core: frame %u", n + 1); ps1_host_mark(m); }
#ifdef PS1_BIOS_TRACE
    if (n == 1) { extern void ps1_core_bios_trace_install(void); ps1_core_bios_trace_install(); }
#endif
    retro_run();
    {   /* device log: the PS1 pc at the end of each frame, last 16 distinct */
        extern uint32_t psxRegs[]; uint32_t pc = psxRegs[130];
        if (pc_ring[(pc_rn - 1u) & 15u] != pc) pc_ring[pc_rn++ & 15u] = pc;
    }
#ifdef PS1_CPU_REPORT
    { extern void ps1_core_cpu_sample(void); ps1_core_cpu_sample(); }
#endif
    if (n < 12) { snprintf(m, sizeof m, "core: frame %u done", n + 1); ps1_host_mark(m); }
    ++n;
}
/* Load a retro_serialize image made on the Mac host (same core, same options). 0 on success.
   The state (~4.3 MB) is read straight from the file into the core: no whole-file buffer. */
struct PcsxSaveFuncs {
    void *(*open)(const char *, const char *); int (*read)(void *, void *, uint32_t);
    int (*write)(void *, const void *, uint32_t); long (*seek)(void *, long, int); void (*close)(void *);
};
extern struct PcsxSaveFuncs SaveFuncs;
static struct { void *f; uint32_t pos, size; bool bad; } st_in;
static void *st_open(const char *name, const char *mode) { (void)name; return mode[0] == 'r' ? &st_in : NULL; }
static int st_read(void *file, void *buf, uint32_t len) {
    (void)file; uint32_t done = 0;
    while (done < len) {
        uint32_t want = len - done > 0x10000 ? 0x10000 : len - done;
        int got = st_in.pos < st_in.size ? ps1_host_pread(st_in.f, st_in.pos, (uint8_t *)buf + done, want) : 0;
        if (got <= 0) { st_in.bad = true; memset((uint8_t *)buf + done, 0, len - done); break; }
        done += (uint32_t)got; st_in.pos += (uint32_t)got;
    }
    return (int)len;
}
static int st_write(void *file, const void *buf, uint32_t len) { (void)file; (void)buf; (void)len; return -1; }
static long st_seek(void *file, long offs, int whence) {
    (void)file;
    if (whence == SEEK_CUR) st_in.pos += (uint32_t)offs; else if (whence == SEEK_SET) st_in.pos = (uint32_t)offs; else return -1;
    return (long)st_in.pos;
}
static void st_close(void *file) { (void)file; }
int ps1_core_load_state(const char *path) {
    void *f = ps1_host_open(path);
    if (!f) return -1;
    st_in.f = f; st_in.pos = 0; st_in.size = ps1_host_size(f); st_in.bad = false;
    struct PcsxSaveFuncs saved = SaveFuncs;
    SaveFuncs = (struct PcsxSaveFuncs){st_open, st_read, st_write, st_seek, st_close};
    bool ok = st_in.size && retro_unserialize(path, st_in.size);
    SaveFuncs = saved;
    ps1_host_close(f);
    return ok && !st_in.bad ? 0 : st_in.bad ? -3 : -4;
}
int nano_core_diag(char *out, int cap);   /* nano-pcsx-drc libpcsxcore/cdrom.c (DRC lib only) */
unsigned ps1_core_diag(char *out, unsigned cap) {
    unsigned n = 0;
#define P(...) do { if (n < cap) { int r_ = snprintf(out + n, cap - n, __VA_ARGS__); if (r_ > 0) n += (unsigned)r_; } if (n >= cap) n = cap - 1; } while (0)
    if (!cap) return 0;
    out[0] = 0;
    P("video %u picture %d disc win %u err %u interp %d smcfile %d\n", (unsigned)video_frames, (int)has_picture, (unsigned)disc_windows, (unsigned)disc_errors, (int)use_interp, (int)smc_file);
    {   /* GPU front: status (bit 23 = display blanked), display source and size, draw area (E3/E4), and VRAM lit samples in the display rectangle */
        extern struct ps1_gpu_peek { uint32_t regs[16]; uint16_t *vram; uint32_t status, gp0, ex_regs[8]; struct { short hres, vres, x, y, w, h, x1, x2, y1, y2, src_x, src_y; } screen; } gpu;
        extern const unsigned gpulib_vram_pitch __attribute__((weak));
        unsigned pitch = &gpulib_vram_pitch ? gpulib_vram_pitch : 1024u, lit = 0, n_ = 0;
        if (gpu.vram) for (unsigned y = 0; y < 240u; y += 8u) for (unsigned x = 0; x < 320u; x += 8u) {
            unsigned vx = ((unsigned)gpu.screen.src_x + x) & 1023u, vy = ((unsigned)gpu.screen.src_y + y) & 511u;
            ++n_; lit += gpu.vram[vy * pitch + vx] != 0;
        }
        P("gpu status %08x blank %d res %dx%d src %d,%d ex %06x %06x %06x vram lit %u/%u\n", (unsigned)gpu.status, (int)(gpu.status >> 23 & 1u), (int)gpu.screen.hres, (int)gpu.screen.vres,
          (int)gpu.screen.src_x, (int)gpu.screen.src_y, (unsigned)gpu.ex_regs[3] & 0xffffffu, (unsigned)gpu.ex_regs[4] & 0xffffffu, (unsigned)gpu.ex_regs[5] & 0xffffffu, lit, n_);
    }
    P("dma starts"); for (unsigned i = 0; i < 7; ++i) P(" %u:%u", i, (unsigned)dma_n[i]);
#ifdef NANO_DRC
    { extern uint32_t ps1_icache_flushes, ps1_drc_flushes; P(" icflush %u drcflush %u", (unsigned)ps1_icache_flushes, (unsigned)ps1_drc_flushes); }
#endif
    P("\npcs"); for (unsigned i = 0; i < 16; ++i) P(" %08x", (unsigned)pc_ring[(pc_rn + i) & 15u]);
    P("\n");
#ifdef NANO_DRC
    if (n + 1 < cap) { int r = nano_core_diag(out + n, (int)(cap - n)); if (r > 0) n += (unsigned)r; if (n >= cap) n = cap - 1; }
#endif
    P("log:\n");
    for (unsigned i = 0; i < LOG_KEEP; ++i) { const char *l = log_keep[(log_kn + i) % LOG_KEEP]; if (l[0]) P(" %s\n", l); }
#undef P
    out[n] = 0;
    return n;
}
const uint16_t *ps1_core_pixels(void) { return picture; }
unsigned ps1_core_period(void) { return period; }
void ps1_core_stats(uint32_t out[8]) {
    out[0] = video_frames; out[1] = has_picture; out[2] = disc_windows; out[3] = disc_us;
    out[4] = disc_errors; out[5] = audio_drops; out[6] = card_changes; out[7] = index_file.length;
}
#ifdef PS1_CPU_REPORT   /* NanoEmu only: where the PS1 CPU is (psxRegs words: GPR 0-33, CP0 34-65, pc 130, cycle 132) */
extern uint32_t psxRegs[];
static uint32_t cpu_snap[16], cpu_ring[16], cpu_rn;
void ps1_core_cpu_sample(void) {   /* after each retro_run: ring of frame-end PCs, and the first reserved-instruction fault */
    const uint32_t *r = psxRegs; uint32_t pc = r[130];
    if (cpu_ring[(cpu_rn - 1u) & 15u] != pc) cpu_ring[cpu_rn++ & 15u] = pc;
    if (!cpu_snap[0] && (r[34 + 13] >> 2 & 31u) == 10u) {
        cpu_snap[0] = pc; cpu_snap[1] = r[34 + 14]; cpu_snap[2] = r[31]; cpu_snap[3] = r[29];
        for (unsigned i = 0; i < 12; ++i) cpu_snap[4 + i] = cpu_ring[(cpu_rn - 12u + i) & 15u];
    }
}
void ps1_core_cpu_snap(uint32_t out[16]) { memcpy(out, cpu_snap, sizeof cpu_snap); }
#ifdef PS1_JUMP_TRACE   /* with -Wl,--wrap=ndrc_get_addr_ht: the dynarec's indirect-jump lookups, last 64 distinct */
static uint32_t jt[64], jt_n, jt_snap[64], jt_snapped;
void *__real_ndrc_get_addr_ht(uint32_t vaddr, void *ht);
void *__wrap_ndrc_get_addr_ht(uint32_t vaddr, void *ht) {
    if (jt[(jt_n - 1u) & 63u] != vaddr) jt[jt_n++ & 63u] = vaddr;
    if (!jt_snapped && vaddr == PS1_JUMP_TRACE) { jt_snapped = 1; for (unsigned i = 0; i < 64; ++i) jt_snap[i] = jt[(jt_n + i) & 63u]; }
    return __real_ndrc_get_addr_ht(vaddr, ht);
}
void ps1_core_jumps(uint32_t out[64]) { memcpy(out, jt_snapped ? jt_snap : jt, sizeof jt); }
#endif
#ifdef PS1_BIOS_TRACE   /* HLE BIOS calls (selected A/B entries), last 32: type<<8|call, ra, a0, a1 */
extern void (*biosA0[256])(void), (*biosB0[256])(void);
static uint32_t bt[32][4], bt_n;
static void (*bt_orig[2][256])(void);
static void bt_log(unsigned id) { const uint32_t *r = psxRegs; uint32_t *e = bt[bt_n++ & 31u]; e[0] = id; e[1] = r[31]; e[2] = r[4]; e[3] = r[5];
#ifdef PS1_JUMP_TRACE   /* interleave: the BIOS call and its ra, in jump order */
    if (!jt_snapped) { jt[jt_n++ & 63u] = 0xb0000000u | id; jt[jt_n++ & 63u] = r[31]; }
#endif
}
#define BTW(t, c) static void bt_##t##_##c(void) { bt_log((t) << 8 | 0x##c); bt_orig[t][0x##c](); }
BTW(0, 41) BTW(0, 42) BTW(0, 43) BTW(0, 44) BTW(0, 51) BTW(0, 9f) BTW(0, a0) BTW(0, a4) BTW(0, a5) BTW(0, a6) BTW(0, 3f)
BTW(1, 32) BTW(1, 33) BTW(1, 34) BTW(1, 36) BTW(1, 42) BTW(1, 43) BTW(1, 08) BTW(1, 0c) BTW(1, 0d) BTW(1, 18)
#define BTI(t, c, tab) if (tab[0x##c]) { bt_orig[t][0x##c] = tab[0x##c]; tab[0x##c] = bt_##t##_##c; }
void ps1_core_bios_trace_install(void) {
    BTI(0, 41, biosA0) BTI(0, 42, biosA0) BTI(0, 43, biosA0) BTI(0, 44, biosA0) BTI(0, 51, biosA0) BTI(0, 9f, biosA0) BTI(0, a0, biosA0) BTI(0, a4, biosA0) BTI(0, a5, biosA0) BTI(0, a6, biosA0) BTI(0, 3f, biosA0)
    BTI(1, 32, biosB0) BTI(1, 33, biosB0) BTI(1, 34, biosB0) BTI(1, 36, biosB0) BTI(1, 42, biosB0) BTI(1, 43, biosB0) BTI(1, 08, biosB0) BTI(1, 0c, biosB0) BTI(1, 0d, biosB0) BTI(1, 18, biosB0)
}
void ps1_core_bios(uint32_t out[128]) { for (unsigned i = 0; i < 32; ++i) memcpy(out + 4 * i, bt[(bt_n + i) & 31u], 16); }
#endif
void ps1_core_cpu(uint32_t out[16]) {
    const uint32_t *r = psxRegs; uint32_t pc = r[130];
    const uint8_t *ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    out[0] = pc; out[1] = r[34 + 14]; out[2] = r[31]; out[3] = r[29]; out[4] = r[2]; out[5] = r[4]; out[6] = r[34 + 12]; out[7] = r[34 + 13];
#ifdef PS1_PEEK   /* testing: 4 words at PS1_PEEK and 4 at PS1_PEEK2 instead of 8 at pc */
    for (unsigned i = 0; i < 8; ++i) { uint32_t a = ((i < 4 ? PS1_PEEK : PS1_PEEK2) & 0x1ffffcu) + 4u * (i & 3u); out[8 + i] = ram && a < 0x200000u ? *(const uint32_t *)(ram + a) : 0u; }
#else
    for (unsigned i = 0; i < 8; ++i) { uint32_t a = (pc & 0x1ffffcu) + 4u * i; out[8 + i] = ram && a < 0x200000u ? *(const uint32_t *)(ram + a) : 0u; }
#endif
}
#endif

#ifdef NANO_DRC
/* ari64 host hooks. One flat address space: "mapping" is a page-aligned heap block
   (DRAM sections are cached and executable), protection changes are no-ops. */
#include <stdlib.h>
#include <sys/mman.h>
uint32_t ps1_drc_bytes, ps1_drc_flushes;
#ifdef NANO_DRC
/* linked with -Wl,--wrap=new_dyna_pcsx_mem_isolate: the game flushed the PS1 icache (cache isolated,
   then back): code may have been written by CPU stores, which the dynarec no longer checks per store */
uint32_t ps1_icache_flushes;
void __real_new_dyna_pcsx_mem_isolate(int enable);
void new_dynarec_invalidate_all_pages(void);
void __wrap_new_dyna_pcsx_mem_isolate(int enable) {
    __real_new_dyna_pcsx_mem_isolate(enable);
#if !defined(NANO_SMC_CHECK) && !defined(NANO_NO_SMC_CHECK)
    if (!enable) { new_dynarec_invalidate_all_pages(); ++ps1_icache_flushes; }
#endif
}
#endif
/* The dynarec is set up twice (before and after the disc is parsed) and maps a 4 MB
   translation cache each time; PCSX then callocs 8 MB of lookup tables (LUTs). The heap
   (SDK v13: 10.25 MB main region + 0.75 MB tail + 4.1 MB HEAP2) only fits both when the
   cache goes in HEAP2 and the old cache is freed: hold 8 MB of the main region while the
   cache is allocated, then let it go for the LUT calloc that follows. */
static struct { void *addr, *raw; } maps[4];
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    (void)addr; (void)prot; (void)flags; (void)fd; (void)off;
    void *hold = len >= 0x100000u ? malloc(0x800000u + 4096u) : 0;
    uint8_t *raw = malloc(len + 4096);
    free(hold);
    { char m[64]; snprintf(m, sizeof m, "drc: mmap %u -> %p", (unsigned)len, (void *)raw); ps1_host_mark(m); }
    if (!raw) return MAP_FAILED;
    ps1_drc_bytes += len;
    void *a = (void *)(((uintptr_t)raw + 4095) & ~(uintptr_t)4095);
    for (unsigned i = 0; i < 4; ++i) if (!maps[i].addr) { maps[i].addr = a; maps[i].raw = raw; break; }
    return a;
}
int munmap(void *addr, size_t len) {
    for (unsigned i = 0; i < 4; ++i) if (maps[i].addr == addr && addr) {
        free(maps[i].raw); maps[i].addr = maps[i].raw = 0; ps1_drc_bytes -= len; ps1_host_mark("drc: munmap"); break; }
    return 0;
}
int mprotect(void *addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
long sysconf(int name) { (void)name; return 4096; }
/* clean D to PoU, invalidate I and the branch predictor */
void nano_clear_cache(void *begin, void *end) {
    uintptr_t a = (uintptr_t)begin & ~(uintptr_t)31, e = (uintptr_t)end;
    if (!ps1_drc_flushes++) ps1_host_mark("drc: first cache flush");
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" : : "r"(p) : "memory");
    __asm__ volatile("dsb" : : : "memory");
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" : : "r"(p) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 6\n dsb\n isb" : : "r"(0) : "memory");
}
#endif
char *ps1_core_card(void) { extern char Mcd1Data[]; return Mcd1Data; }
