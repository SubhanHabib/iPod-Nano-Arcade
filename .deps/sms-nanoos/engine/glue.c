/* PicoDrive Master System / Game Gear (DrZ80) <-> NanoOS host. Newlib headers, the same
 * defines as nano-picodrive-sms.a; the host only sees sms_core.h. Based on the Genesis glue. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <pico/pico_int.h>
#include "../src/sms_core.h"

void *malloc(size_t); void free(void *); void *calloc(size_t, size_t); void *realloc(void *, size_t);
static uint16_t screen[240 * 320] __attribute__((aligned(8)));
static int16_t sound[2 * 1024] __attribute__((aligned(8)));
static int view_top = 24, view_lines = 192, view_left, view_width = 256;

void *plat_mmap(unsigned long addr, size_t size, int need_exec, int is_fixed) {
    (void)addr; (void)need_exec; (void)is_fixed;
    void *p = malloc(size);
    if (p) memset(p, 0, size);
    return p;
}
void *plat_mremap(void *ptr, size_t oldsize, size_t newsize) { (void)oldsize; return realloc(ptr, newsize); }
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
void mp3_update(s32 *buffer, int length, int stereo) { (void)buffer; (void)length; (void)stereo; }
void mp3_start_play(void *f, int pos) { (void)f; (void)pos; }
/* newlib odds: no files, its stdio allocates through the SDK heap */
struct _reent;
void *_malloc_r(struct _reent *r, size_t n) { (void)r; return malloc(n); }
void _free_r(struct _reent *r, void *p) { (void)r; free(p); }
void *_calloc_r(struct _reent *r, size_t a, size_t b) { (void)r; return calloc(a, b); }
void *_realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return realloc(p, n); }
int _close(int f) { (void)f; return -1; }
int _fstat(int f, struct stat *s) { (void)f; (void)s; return -1; }
int _gettimeofday(struct timeval *t, void *z) { (void)z; if (t) t->tv_sec = t->tv_usec = 0; return 0; }
int _isatty(int f) { (void)f; return 0; }
int _lseek(int f, int o, int w) { (void)f; (void)o; (void)w; return -1; }
int _open(const char *p, int f, int m) { (void)p; (void)f; (void)m; return -1; }
int _read(int f, void *b, size_t n) { (void)f; (void)b; (void)n; return -1; }
int _write(int f, const void *b, size_t n) { (void)f; (void)b; return (int)n; }
void *_sbrk(ptrdiff_t n) { (void)n; return (void *)-1; }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
int _getpid(void) { return 1; }
void _exit(int c) { (void)c; for (;;) {} }

#define RING 8192u
static int16_t ring[RING * 2];
static uint32_t rw, rr;
static void write_sound(int bytes) {
    unsigned n = (unsigned)bytes / 4;
    const int16_t *s = PicoIn.sndOut;
    for (unsigned i = 0; i < n && rw - rr < RING; ++i) {
        uint32_t k = rw++ % RING;
        ring[k * 2] = s[i * 2]; ring[k * 2 + 1] = s[i * 2 + 1];
    }
}
unsigned sms_core_audio(int16_t *out, unsigned max, unsigned *rate) {
    unsigned n = 0;
    while (n < max && rr != rw) { uint32_t k = rr++ % RING; out[n * 2] = ring[k * 2]; out[n * 2 + 1] = ring[k * 2 + 1]; ++n; }
    *rate = (unsigned)PicoIn.sndRate;
    return n;
}
/* PicoCartAlloc's shape for 8-bit carts: a power of two, at least 64 KB, 4 bytes of padding */
void *sms_rom_buffer(size_t size) {
    size_t capacity = 1;
    while (capacity < size) capacity <<= 1;
    if (capacity < 0x10000) capacity = 0x10000;
    if (capacity - size < 4) capacity += 4;
    return plat_mmap(0, capacity, 0, 0);
}
const char *sms_core_start(void *rom, size_t size, int gg) {
    PicoIn.opt = POPT_EN_STEREO | POPT_EN_PSG | POPT_EN_Z80 | POPT_ACC_SPRITES | POPT_DIS_32C_BORDER |
                 (gg ? POPT_EN_GG_LCD : POPT_EN_YM2413);
    PicoIn.autoRgnOrder = 0x184;
    PicoInit();
    if (size >= 0x4200 && (size & 0x3fff) == 0x200) {   /* copier header */
        size -= 0x200;
        memmove(rom, (uint8_t *)rom + 0x200, size);
    }
    PicoIn.AHW = PAHW_SMS | (gg ? PAHW_GG : 0);
    if (PicoCartInsert(rom, (unsigned)size, NULL)) return "cartridge not recognised";
    PicoSetInputDevice(0, PICO_INPUT_PAD_3BTN);
    PicoSetInputDevice(1, PICO_INPUT_NOTHING);
    PicoDrawSetOutFormat(PDF_RGB555, 0);
    PicoDrawSetOutBuf(screen, 320 * 2);
    PicoLoopPrepare();
    PicoIn.sndRate = 44100;
    PicoIn.sndOut = sound;
    PicoIn.writeSound = write_sound;
    PsndRerate(0);
    return NULL;
}
void sms_core_frame(unsigned pad) { PicoIn.pad[0] = (unsigned short)pad; PicoIn.skipFrame = 0; PicoFrame(); }
const uint16_t *sms_core_pixels(int view[4]) {
    view[0] = view_left; view[1] = view_top; view[2] = view_width; view[3] = view_lines;
    return screen;
}
unsigned sms_core_period(void) { return Pico.m.pal ? 20000u : 16667u; }
/* Battery memory for the save file; 0 bytes when the cartridge has none. */
uint8_t *sms_core_save(uint32_t *size) {
    *size = Pico.sv.data && (Pico.sv.flags & SRF_ENABLED) ? Pico.sv.size : 0;
    return Pico.sv.data;
}
