/* QuickNES (libretro QuickNES_Core nes_emu, GPLv2+) <-> NanoOS host.
 * No files: the cartridge comes from a memory buffer. The host only sees nes_core.h. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include "Nes_Emu.h"
#include "Data_Reader.h"
#include "../src/nes_core.h"

extern "C" {
void *malloc(size_t); void free(void *); void *calloc(size_t, size_t); void *realloc(void *, size_t);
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
}

enum { RATE = 44100 };
static Nes_Emu *emu;
static uint8_t *video;
static uint32_t palette[256];
static int16_t mono[4096];

const char *nes_core_start(const void *rom, size_t size) {
    emu = new Nes_Emu;
    if (!emu) return "no memory for the emulator";
    if (const char *e = emu->set_sample_rate(RATE)) return e;
    emu->set_palette_range(0);
    long pitch = Nes_Emu::buffer_width;
    video = (uint8_t *)calloc((size_t)pitch, (size_t)emu->buffer_height() + 2);
    if (!video) return "no memory for the picture";
    emu->set_pixels(video, pitch);
    Mem_File_Reader reader(rom, (long)size);
    if (const char *e = emu->load_ines(reader)) return e;
    return 0;
}
void nes_core_frame(unsigned pad) {
    emu->emulate_frame((int)pad, 0);
    const Nes_Emu::frame_t &f = emu->frame();
    for (int i = 0; i < 256; ++i) {
        int c = f.palette[i];
        if ((unsigned)c >= (unsigned)Nes_Emu::color_table_size) c = 0x0f;
        const Nes_Emu::rgb_t &rgb = Nes_Emu::nes_colors[c];
        palette[i] = 0xff000000u | (uint32_t)rgb.red << 16 | (uint32_t)rgb.green << 8 | rgb.blue;
    }
}
const uint8_t *nes_core_pixels(long *pitch) {
    const Nes_Emu::frame_t &f = emu->frame();
    *pitch = f.pitch;
    return f.pixels;
}
const uint32_t *nes_core_palette(void) { return palette; }
unsigned nes_core_period(void) { return 16639u; }   /* NTSC 60.1 Hz (QuickNES has no PAL timing) */
unsigned nes_core_audio(int16_t *out, unsigned max, unsigned *rate) {
    long n = emu->read_samples(mono, 4096);
    if (n < 0) n = 0;
    if ((unsigned long)n > max) n = (long)max;
    for (long i = 0; i < n; ++i) out[i * 2] = out[i * 2 + 1] = mono[i];
    *rate = RATE;
    return (unsigned)n;
}
unsigned nes_core_info(unsigned what) {
    if (!emu || !emu->cart()) return 0;
    const Nes_Cart *c = emu->cart();
    switch (what) {
    case 0: return (unsigned)c->mapper_code();
    case 1: return (unsigned)c->prg_size();
    case 2: return (unsigned)c->chr_size();
    default: return (unsigned)emu->error_count();
    }
}
/* Battery memory for the save file; 0 bytes when the cartridge has none. */
uint8_t *nes_core_save(uint32_t *size) { *size = emu->has_battery_ram() ? Nes_Emu::high_mem_size : 0; return emu->high_mem(); }
