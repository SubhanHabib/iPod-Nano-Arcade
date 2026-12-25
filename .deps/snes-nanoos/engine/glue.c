/* snes9x2002 <-> NanoOS host: stands in for libretro/libretro.c (no libretro callbacks).
 * ARM mode, newlib headers, the same defines as nano-snes9x2002.a; the host only sees snes_core.h. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <streams/memory_stream.h>
#include "snes9x.h"
#include "memmap.h"
#include "cpuexec.h"
#include "apu.h"
#include "ppu.h"
#include "gfx.h"
#include "soundux.h"
#include "display.h"
#include "../src/snes_core.h"

#define RATE 32000u
bool8 ROMAPUEnabled = 0;
bool overclock_cycles = false;
int one_c, slow_one_c, two_c;
static uint32 joys[5];
static int shown_w = 256, shown_h = 224;
static uint8 *screen_block;

/* ---- in-memory STREAM (ROM load, snapshots) ---- */
unsigned char *s9x_stream_buffer = NULL;
unsigned long long s9x_stream_buffer_size = 0;
void S9xSetStreamBuffer(unsigned char *b, unsigned long long n) { s9x_stream_buffer = b; s9x_stream_buffer_size = n; }
static memstream_t *s_stream;
static int s_open(const char *f, const char *m) { (void)f; s_stream = memstream_open(s9x_stream_buffer, s9x_stream_buffer_size, m && !strcmp(m, "wb")); return 1; }
static int s_read(void *p, int l) { return (int)memstream_read(s_stream, p, l); }
static int s_write(void *p, int l) { return (int)memstream_write(s_stream, p, l); }
static void s_close(void) { memstream_close(s_stream); s_stream = NULL; }
int (*statef_open)(const char *, const char *) = s_open;
int (*statef_read)(void *, int) = s_read;
int (*statef_write)(void *, int) = s_write;
void (*statef_close)(void) = s_close;

/* ---- core callbacks ---- */
uint32 S9xReadJoypad(int which) { return which < 5 ? joys[which] : 0; }
bool8 S9xDeinitUpdate(int width, int height) { shown_w = width; shown_h = height; return TRUE; }
bool8 S9xContinueUpdate(int width, int height) { (void)width; (void)height; return TRUE; }
void S9xLoadSDD1Data(void) {}
bool8 S9xReadMousePosition(int w, int *x, int *y, uint32 *b) { (void)w; (void)x; (void)y; (void)b; return FALSE; }
bool8 S9xReadSuperScopePosition(int *x, int *y, uint32 *b) { (void)x; (void)y; (void)b; return FALSE; }
bool JustifierOffscreen(void) { return false; }
void S9xToggleSoundChannel(int c) { (void)c; }
void S9xGenerateSound(void) {}
void S9xExit(void) { for (;;) {} }
void S9xMessage(int a, int b, const char *msg) { (void)a; (void)b; (void)msg; }

/* ---- newlib odds: no files, allocation through the SDK heap ---- */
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

const char *sn_core_init(void) {
    memset(&Settings, 0, sizeof Settings);
    Settings.SoundPlaybackRate = RATE;
    Settings.Stereo = TRUE;
    Settings.CyclesPercentage = 100;
    Settings.H_Max = SNES_CYCLES_PER_SCANLINE;
    Settings.SkipFrames = AUTO_FRAMERATE;
    Settings.Shutdown = Settings.ShutdownMaster = TRUE;
    Settings.FrameTimePAL = 20000;
    Settings.FrameTimeNTSC = 16667;
    Settings.FrameTime = Settings.FrameTimeNTSC;
    Settings.Transparency = TRUE;
    Settings.SixteenBit = TRUE;
    Settings.AutoSaveDelay = 30;
    Settings.SpeedHacks = TRUE;
    Settings.HBlankStart = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
    Settings.InterpolatedSound = TRUE;
    CPU.Flags = 0;
    if (!MemoryInit()) return "no memory for the console";
    if (!S9xInitAPU()) return "no memory for the sound chip";
    /* The ARM renderers use a fixed 640-byte pitch and expect SubScreen exactly 2 MiB after
       Screen (mode7prio hard-codes it). Only 240 lines of each are drawn, so one 2.25 MiB block
       holds Screen, both depth buffers (in the unused gap) and SubScreen. */
    const unsigned lines = 640u * 240u, safety = 128u;
    screen_block = calloc(1, 0x200000u + lines + 2u * safety);
    if (!screen_block) return "no memory for the screen";
    GFX.Screen_buffer = screen_block;
    GFX.Screen = screen_block + safety;
    GFX.SubScreen = GFX.Screen + 0x200000u;
    GFX.ZBuffer_buffer = GFX.SubZBuffer_buffer = NULL;
    GFX.ZBuffer = GFX.Screen + 0x80000u;
    GFX.SubZBuffer = GFX.Screen + 0x100000u;
    GFX.Pitch = 2048;
    if (!S9xInitSound() || !S9xGraphicsInit()) return "graphics init failed";
    GFX.Delta = (GFX.SubScreen - GFX.Screen) >> 1;
    GFX.DepthDelta = GFX.SubZBuffer - GFX.ZBuffer;
    return NULL;
}

const char *sn_core_start(const void *file, size_t size) {
    S9xSetStreamBuffer((unsigned char *)(uintptr_t)file, size);
    if (!LoadROM()) return "cartridge not recognised";
    S9xReset();
    CPU.APU_APUExecuting = Settings.APUEnabled = 1;
    Settings.SixteenBitSound = true;
    so.stereo = Settings.Stereo;
    S9xSetPlaybackRate(Settings.SoundPlaybackRate);
    S9xSetSoundMute(FALSE);
    S9xSetStreamBuffer(NULL, 0);
    return NULL;
}

/* audio: a fixed share of 32 kHz per frame into a ring the host drains */
#define RING 8192u
static int16_t ring[RING * 2];
static int16_t mix[2 * 1024];
static uint32_t rw, rr, acc;
void sn_core_frame(unsigned pad, int render) {
    joys[0] = (uint32)pad;
    IPPU.RenderThisFrame = render ? TRUE : FALSE;
    S9xMainLoop();
    /* NTSC 60.0988 Hz, PAL 50.007 Hz: whole samples per frame with a remainder accumulator */
    unsigned hz100 = Settings.PAL ? 5001u : 6010u;
    acc += RATE * 100u;
    unsigned n = acc / hz100;
    acc -= n * hz100;
    if (n > 1024) n = 1024;
    S9xMixSamples(mix, (int)n * 2);
    for (unsigned i = 0; i < n && rw - rr < RING; ++i) {
        uint32_t k = rw++ % RING;
        ring[k * 2] = mix[i * 2]; ring[k * 2 + 1] = mix[i * 2 + 1];
    }
}
unsigned sn_core_audio(int16_t *out, unsigned max, unsigned *rate) {
    unsigned n = 0;
    while (n < max && rr != rw) { uint32_t k = rr++ % RING; out[n * 2] = ring[k * 2]; out[n * 2 + 1] = ring[k * 2 + 1]; ++n; }
    *rate = RATE;
    return n;
}
const uint16_t *sn_core_pixels(int view[4]) {
    view[0] = 0; view[1] = 0;
    view[2] = shown_w > 256 ? 256 : shown_w;
    view[3] = shown_h > 239 ? 239 : shown_h;
    return (const uint16_t *)GFX.Screen;
}
unsigned sn_core_period(void) { return Settings.PAL ? 20000u : 16639u; }
const char *sn_core_title(void) { return Memory.ROMName; }
/* Battery memory for the save file; 0 bytes when the cartridge has none. */
uint8_t *sn_core_save(uint32_t *size) {
    unsigned t = Memory.ROMType & 15u;   /* the header's chip list: 2, 5, 6, 9 and 10 come with a battery */
    int battery = t == 2 || t == 5 || t == 6 || t == 9 || t == 10;
    *size = !battery || !Memory.SRAMSize ? 0 : Settings.SuperFX ? 0x8000u : (uint32_t)CPU.Memory_SRAMMask + 1u;
    return Memory.SRAM;
}
