/* NanoOS N64 port layer for Mupen64Plus (GPL-2.0): the frontend the core expects
 * (globals, plugin tables, memory blocks, backends), a 32 KiB-page cartridge cache
 * kept in host word order, and a coroutine: the core runs on its own stack and
 * comes back to the app at every video interrupt, after the 320x240 scan-out.
 * The CPU runs on the ARM new_dynarec; the RSP on cxd4; the RDP is rokuyon's. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#include "port.h"
#include "api/m64p_types.h"
#include "api/m64p_plugin.h"
#include "api/callbacks.h"
#include "backends/api/audio_out_backend.h"
#include "backends/api/clock_backend.h"
#include "backends/api/controller_input_backend.h"
#include "backends/api/storage_backend.h"
#include "backends/api/joybus.h"
#include "device/device.h"
#include "device/memory/memory.h"
#include "device/controllers/game_controller.h"
#include "device/cart/cart.h"
#include "device/pif/pif.h"
#include "device/r4300/r4300_core.h"
#include "device/r4300/cp0.h"
#include "device/rcp/vi/vi_controller.h"
#include "device/rcp/mi/mi_controller.h"
#include "device/rcp/rdp/rdp_core.h"
#include "device/rcp/rsp/rsp_core.h"
#include "main/main.h"
#include "main/rom.h"
#include "main/savestates.h"
#include "plugin/plugin.h"

#define RAM_BYTES   n64_ram_bytes   /* 4 MB, or 8 MB in n64_ram_ext (Expansion Pak) */
#define TC_BYTES    (1u << NANO_TC_BITS)
#define STACK_BYTES 0x40000u
#define SAVE_BYTES  (0x800u + 0x8000u + 0x20000u + 0x8000u)   /* EEPROM 16K, SRAM, flash, Controller Pak */
#define PAGE        32768u

/* ---------------- frontend globals the core expects ---------------- */
struct device g_dev;
void *g_mem_base;
m64p_rom_header ROM_HEADER;
rom_params ROM_PARAMS;
m64p_rom_settings ROM_SETTINGS;
int g_rom_size;
int g_gs_vi_counter, g_rom_pause, g_EmulatorRunning, g_RomWordsLittleEndian = 1;
int g_DebuggerActive;
m64p_handle g_CoreConfig;
m64p_frame_callback g_FrameCallback;
gfx_plugin_functions gfx;
audio_plugin_functions audio;
input_plugin_functions input;
rsp_plugin_functions rsp;
CONTROL Controls[NUM_CONTROLLER];

uint8_t *n64_ram_ext;
unsigned n64_ram_bytes = 0x400000u;
uintptr_t n64_gpu_alias;
unsigned n64_frames, n64_pictures, n64_bank_count, n64_error, n64_gfx_tasks, n64_tc_used;
uint16_t *n64_picture;              /* 320x240 RGB565, on the heap (core_blocks) */
uint8_t n64_picture_cm, n64_picture_cm_ok;   /* see port.h */
uint32_t *(*n64_out_fb)(void);
uint32_t *n64_out_done;
void *n64_dynarec_hash;             /* new_dynarec's 64K x 2 block hash, on the heap */
unsigned n64_rom_reads, n64_rom_evictions;

/* ---------------- log (goes into the app's report) ---------------- */
static char log_text[1536];
static unsigned log_used;
void nano_log(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    if (n > (int)sizeof log_text - 1) return;
    if (log_used + n >= sizeof log_text) {       /* drop the oldest half */
        unsigned keep = log_used / 2;
        memmove(log_text, log_text + log_used - keep, keep);
        log_used = keep;
    }
    memcpy(log_text + log_used, line, n);
    log_used += n;
    log_text[log_used] = 0;
}
const char *n64_log(void) { return log_text; }

void DebugMessage(int level, const char *message, ...)
{
    if (level > M64MSG_WARNING) return;          /* errors and warnings only */
    char line[150];
    va_list ap;
    va_start(ap, message);
    vsnprintf(line, sizeof line, message, ap);
    va_end(ap);
    nano_log("%c %s", level == M64MSG_ERROR ? 'E' : 'W', line);
}
void StateChanged(m64p_core_param param_type, int new_value) { (void)param_type; (void)new_value; }

/* ---------------- memory blocks ---------------- */
static uint8_t *ram_raw, *ram, *tc_raw, *stack_raw, *saves;
static uint32_t sp_mem[0x2000 / 4];
static uint32_t pif_mem[0x800 / 4];
static uint32_t rom_head[0x1000 / 4];            /* first 4 KiB of the cartridge, host word order */
uint8_t *nano_rdp_dram, *nano_rdp_spmem;
uint32_t nano_rdp_dram_size;

uint32_t *mem_base_u32(void *mem_base, uint32_t address)
{
    (void)mem_base;
    if (address < RAM_BYTES) return (uint32_t *)(ram + address);
    if ((address & 0xffffe000u) == MM_RSP_MEM) return sp_mem + ((address & 0x1fffu) >> 2);
    if ((address & 0xfff00000u) == MM_PIF_MEM) return (address - MM_PIF_MEM) < sizeof pif_mem ? pif_mem + ((address - MM_PIF_MEM) >> 2) : NULL;
    if (address >= MM_CART_ROM && address - MM_CART_ROM < sizeof rom_head) return rom_head + ((address - MM_CART_ROM) >> 2);
    return NULL;
}

/* no virtual memory: blocks come from the heap, protection does nothing */
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    (void)addr; (void)len; (void)prot; (void)flags; (void)fd; (void)off;
    return MAP_FAILED;
}
int munmap(void *addr, size_t len) { (void)addr; (void)len; return 0; }
int mprotect(void *addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
long sysconf(int name) { (void)name; return 4096; }

/* clean D to PoU, invalidate I and the branch predictor */
void nano_clear_cache(void *begin, void *end)
{
    uintptr_t a = (uintptr_t)begin & ~(uintptr_t)31, e = (uintptr_t)end;
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" : : "r"(p) : "memory");
    __asm__ volatile("dsb" : : : "memory");
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" : : "r"(p) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 6\n dsb\n isb" : : "r"(0) : "memory");
}

/* the ARM dynarec asks which CPU features it may use (Cortex-A5: no divide, no NEON) */
#include "device/r4300/new_dynarec/arm/arm_cpu_features.h"
arm_cpu_features_t arm_cpu_features;
void detect_arm_cpu_features(void)
{
    memset(&arm_cpu_features, 0, sizeof arm_cpu_features);
    arm_cpu_features.SWP = 1; arm_cpu_features.Half = 1; arm_cpu_features.Thumb = 1;
    arm_cpu_features.FastMult = 1; arm_cpu_features.VFP = 1; arm_cpu_features.EDSP = 1;
    arm_cpu_features.ThumbEE = 0; arm_cpu_features.NEON = 0; arm_cpu_features.VFPv3 = 1;
    arm_cpu_features.TLS = 0; arm_cpu_features.VFPv4 = 0; arm_cpu_features.IDIVa = 0; arm_cpu_features.IDIVt = 0;
}
void print_arm_cpu_features(void) {}

/* ---------------- cartridge page cache (pages in host word order) ---------------- */
static uint8_t **pages;
static uint16_t *ring;
static unsigned npages, cap, loaded, oldest, last_page = ~0u, rom_bytes;
static uint8_t *last_data;
static uint8_t zero_page[16];

static void swap_words(uint8_t *p, unsigned bytes)
{
    uint32_t *w = (uint32_t *)p;
    for (unsigned i = 0; i < bytes / 4; ++i) w[i] = __builtin_bswap32(w[i]);
}

#define PICTURE_BYTES (320u * 240u * 2u)
#define HASH_BYTES (65536u * 2u * sizeof(void *))
unsigned n64_tc_mb(void) { return TC_BYTES >> 20; }
unsigned n64_core_bytes(void) { return (n64_ram_ext ? 0u : RAM_BYTES + 4096) + TC_BYTES + 4096 + STACK_BYTES + SAVE_BYTES + PICTURE_BYTES + HASH_BYTES; }

static int core_blocks(void)
{
    if (!tc_raw) tc_raw = n64_alloc(TC_BYTES + 4096);
    if (n64_ram_ext) { if (ram != n64_ram_ext) memset(n64_ram_ext, 0, RAM_BYTES); ram = n64_ram_ext; }
    else if (!ram_raw) ram_raw = n64_alloc(RAM_BYTES + 4096);
    if (!stack_raw) stack_raw = n64_alloc(STACK_BYTES);
    if (!saves) saves = n64_alloc(SAVE_BYTES);
    if (!n64_picture) { n64_picture = n64_alloc(PICTURE_BYTES); if (n64_picture) memset(n64_picture, 0, PICTURE_BYTES); }
    if (!n64_dynarec_hash) n64_dynarec_hash = n64_alloc(HASH_BYTES);
    if (!tc_raw || (!ram_raw && !n64_ram_ext) || !stack_raw || !saves || !n64_picture || !n64_dynarec_hash) return 0;
    if (!n64_ram_ext) ram = (uint8_t *)(((uintptr_t)ram_raw + 4095) & ~(uintptr_t)4095);
    return 1;
}

int n64_cache_init(unsigned max_pages)
{
    if (!core_blocks()) { n64_error = 2; return 0; }
    rom_bytes = n64_cart_size();
    npages = (rom_bytes + PAGE - 1) / PAGE;
    pages = n64_alloc(npages * sizeof *pages);
    ring = n64_alloc(npages * sizeof *ring);
    if (!pages || !ring) return 0;
    memset(pages, 0, npages * sizeof *pages);
    cap = max_pages < npages ? max_pages : npages;
    if (cap < 4) cap = 4;
    loaded = oldest = 0; last_page = ~0u;
    return 1;
}
unsigned n64_cache_pages(void) { return loaded; }
unsigned n64_cache_cap(void) { return cap; }

int n64_cache_load(unsigned page)
{
    if (page >= npages) return 0;
    if (pages[page]) return 1;
    uint8_t *buf = NULL;
    if (loaded < cap) {
        buf = n64_alloc(PAGE);
        if (!buf) { cap = loaded; if (!cap) return 0; }
    }
    if (loaded >= cap) {
        unsigned victim = ring[oldest];
        buf = pages[victim]; pages[victim] = NULL;
        if (victim == last_page) last_page = ~0u;
        ring[oldest] = (uint16_t)page; oldest = (oldest + 1) % cap;
        ++n64_rom_evictions;
    } else ring[loaded++] = (uint16_t)page;
    unsigned count = rom_bytes - page * PAGE;
    if (count > PAGE) count = PAGE;
    ++n64_rom_reads;
    if (!n64_read_at(page * PAGE, buf, count)) { n64_error = 4; memset(buf, 0, PAGE); }
    else if (count < PAGE) memset(buf + count, 0, PAGE - count);
    swap_words(buf, PAGE);
    pages[page] = buf;
    return 1;
}

static inline const uint8_t *rom_page(unsigned page)
{
    if (page == last_page) return last_data;
    if (page >= npages) return NULL;
    if (!pages[page] && !n64_cache_load(page)) { n64_error = 2; return NULL; }
    last_page = page; last_data = pages[page];
    return last_data;
}

uint32_t nano_rom_word(uint32_t addr)
{
    const uint8_t *p = rom_page(addr / PAGE);
    return p ? *(const uint32_t *)(p + (addr % PAGE & ~3u)) : 0;
}

#ifndef N64_MK64_NOAUDIO
#define N64_MK64_NOAUDIO 1   /* 0 = run Mario Kart 64's audio frame code as before */
#endif
/* Mario Kart 64 (USA): the audio thread mixes sound every frame, and this port never plays
   sound (audio tasks are dropped in nano_rsp.c).  When set, the call to synthesis_execute
   (0x800b70ec) in create_next_audio_frame_task (jal at 0x800cb6c4) becomes "move v0, a0", so
   the command list is left empty.  Everything else (audio resets, the game's audio messages,
   the task itself) runs as before; returning early from the whole function hangs the game,
   which waits for audio resets.  Patched in RDRAM at a VI once the game runs (IPL3's checksum
   covers this code), only for this ROM, and only if the words still match. */
uint32_t n64_mk64_noaudio;           /* 0 off, 1 = game matched, 2 = patched (Debug overlay) */
#if N64_MK64_NOAUDIO
static void mk64_noaudio_patch(void)
{
    uint32_t *w = (uint32_t *)g_dev.rdram.dram + 0xcb6c4u / 4u;
    if (w[0] != 0x0c02dc3bu || w[1] != 0x86270000u) return;   /* not loaded yet (or changed) */
    w[0] = 0x00801025u;              /* move v0, a0  (was jal synthesis_execute) */
    invalidate_r4300_cached_code(&g_dev.r4300, 0x800cb6c4u, 4);
    invalidate_r4300_cached_code(&g_dev.r4300, 0xa00cb6c4u, 4);
    n64_mk64_noaudio = 2;
}
#endif

static void rom_dma_copy(uint8_t *dram, uint32_t dram_addr, uint32_t cart_addr, uint32_t length, size_t rom_size)
{
    while (length) {
        unsigned off = cart_addr % PAGE, n = PAGE - off;
        if (n > length) n = length;
        const uint8_t *src = cart_addr < rom_size ? rom_page(cart_addr / PAGE) : NULL;
        if (src && cart_addr + n > rom_size) n = rom_size - cart_addr;
        unsigned i = 0;
        if (!src) {
            for (; i < n; ++i) dram[(dram_addr + i) ^ S8] = 0;
        } else if (((dram_addr ^ cart_addr) & 3) == 0) {
            for (; i < n && ((cart_addr + i) & 3); ++i) dram[(dram_addr + i) ^ S8] = src[(off + i) ^ S8];
            unsigned words = (n - i) / 4;
            memcpy(dram + dram_addr + i, src + off + i, words * 4);
            i += words * 4;
            for (; i < n; ++i) dram[(dram_addr + i) ^ S8] = src[(off + i) ^ S8];
        } else {
            for (; i < n; ++i) dram[(dram_addr + i) ^ S8] = src[(off + i) ^ S8];
        }
        dram_addr += n; cart_addr += n; length -= n;
    }
}

void nano_rom_dma(uint8_t *dram, uint32_t dram_addr, uint32_t cart_addr, uint32_t length, size_t rom_size, size_t dram_size)
{
    if (dram_addr >= dram_size) return;
    if (length > dram_size - dram_addr) length = dram_size - dram_addr;
    rom_dma_copy(dram, dram_addr, cart_addr, length, rom_size);
}

#include "device/controllers/paks/mempak.h"
#include "eeprom16.h"
/* the byte-order helpers of main/util.c (not built here) that mempak.c needs */
uint8_t load_beu8(const unsigned char *p) { return p[0]; }
uint16_t load_beu16(const unsigned char *p) { return (uint16_t)(p[0] << 8 | p[1]); }
void store_beu8(uint8_t v, unsigned char *p) { p[0] = v; }
void store_beu16(uint16_t v, unsigned char *p) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
void store_beu32(uint32_t v, unsigned char *p) { store_beu16((uint16_t)(v >> 16), p); store_beu16((uint16_t)v, p + 2); }
/* ---------------- backends ---------------- */
static uint32_t pad_input;
static m64p_error get_input(void *cin, uint32_t *value) { (void)cin; *value = pad_input; return M64ERR_SUCCESS; }
static const struct controller_input_backend_interface icin = { get_input };

struct mem_storage { uint8_t *data; size_t size; };
static struct mem_storage eep_st, sra_st, fla_st, pak_st;
static struct mempak pak;
static unsigned save_used;   /* bit per kind the game has written */
static uint8_t *st_data(const void *s) { return ((const struct mem_storage *)s)->data; }
static size_t st_size(const void *s) { return ((const struct mem_storage *)s)->size; }
static void st_save(void *s, size_t start, size_t size) {
    (void)start; (void)size;
    save_used |= s == &eep_st ? 1u : s == &sra_st ? 2u : s == &fla_st ? 4u : 8u;
}
static const struct storage_backend_interface istorage = { st_data, st_size, st_save };

static time_t clock_time(void *c) { (void)c; return 946684800; }   /* 1 Jan 2000 */
static const struct clock_backend_interface iclock = { clock_time };

static void aout_freq(void *a, unsigned int f) { (void)a; (void)f; }
static void aout_push(void *a, const void *s, size_t n) { (void)a; (void)s; (void)n; }
static const struct audio_out_backend_interface iaout = { aout_freq, aout_push };

/* ---------------- plugins ---------------- */
extern void nano_rdp_reset(void);
extern void nano_rdp_run(uint32_t *dpc);
void nano_rsp_init(RSP_INFO info, unsigned long max_address);
unsigned int nano_rsp_cycles(unsigned int cycles);

uint32_t (*n64_usec)(void);
uint32_t n64_us_rsp, n64_us_rdp, n64_us_vi;
int n64_gpu;
int n64_gpu_rc;
uint32_t *(*n64_lcd_back)(void);
int nano_gl_open(uint8_t *rdram, uint8_t *dmem, uint8_t *imem, uint32_t **regs, uint8_t *header, uint32_t *(*lcd_back)(void));
void nano_gl_vi(void);
static uint32_t no_clock(void) { return 0; }
void nano_rdp_interrupt(int bit) { g_dev.mi.regs[MI_INTR_REG] |= 1u << bit; }
static void gfx_rdp_list(void)
{
    uint32_t t0 = n64_usec();
    nano_rdp_run(&g_dev.dp.dpc_regs[DPC_START_REG]);
    n64_us_rdp += n64_usec() - t0;
}
/* RSP time without the RDP lists it hands over (those count as RDP) */
static unsigned int rsp_cycles_timed(unsigned int cycles)
{
    uint32_t t0 = n64_usec(), d0 = n64_us_rdp;
    unsigned int r = nano_rsp_cycles(cycles);
    n64_us_rsp += (n64_usec() - t0) - (n64_us_rdp - d0);
    return r;
}
static void gfx_nothing(void) {}
static void check_interrupts(void) {}

/* ---------------- scan-out ---------------- */
static unsigned column_width;
static uint16_t columns[320];
static int changed;
static inline void put(uint16_t *d, uint16_t v) { if (*d != v) { *d = v; changed = 1; } }
static inline uint16_t c16(uint32_t v) { return (v & 0xffc0) | ((v >> 1) & 31) | ((v >> 5) & 32); }
static inline uint16_t c32(uint32_t w) { return ((w >> 27) << 11) | (((w >> 18) & 63) << 5) | ((w >> 11) & 31); }

static void scan_picture(void)
{
    const uint32_t *r = g_dev.vi.regs;
    unsigned mode = r[VI_STATUS_REG] & 3, start = r[VI_ORIGIN_REG] & 0xffffff, stride = r[VI_WIDTH_REG] & 0xfff;
    unsigned hs = r[VI_H_START_REG], vs = r[VI_V_START_REG];
    unsigned hvideo = ((hs & 0x3ff) - ((hs >> 16) & 0x3ff)) & 0x3ff, vvideo = (((vs & 0x3ff) - ((vs >> 16) & 0x3ff)) & 0x3ff) / 2;
    unsigned xs = r[VI_X_SCALE_REG] & 0xfff, ys = r[VI_Y_SCALE_REG] & 0xfff;
    unsigned width = ((xs ? xs : 0x200) * hvideo) >> 10, height = ((ys ? ys : 0x200) * vvideo) >> 10;
    unsigned bytes = mode == 2 ? 2 : 4;
    changed = n64_picture_cm;   /* rows replace a column-order GPU picture */
    n64_picture_cm = 0;
    if (mode < 2 || !width || !height || !stride || width > 2048 || height > 1024 ||
        start >= RAM_BYTES || ((uint64_t)(height - 1) * stride + width) * bytes > RAM_BYTES - start) {
        for (unsigned i = 0; i < 320 * 240; ++i) put(n64_picture + i, 0);
    } else {
        if (width != column_width) {
            for (unsigned x = 0; x < 320; ++x) columns[x] = x * width / 320;
            column_width = width;
        }
        for (unsigned y = 0; y < 240; ++y) {
            uint32_t row = start + (y * height / 240) * stride * bytes;
            uint16_t *d = n64_picture + y * 320;
            if (bytes == 2) {
                for (unsigned x = 0; x < 320; ++x) put(d + x, c16(*(const uint16_t *)(ram + ((row + columns[x] * 2) ^ 2))));
            } else {
                for (unsigned x = 0; x < 320; ++x) put(d + x, c32(*(const uint32_t *)(ram + row + columns[x] * 4)));
            }
        }
    }
    if (changed) ++n64_pictures;
}
static void scanout(void) { scan_picture(); ++n64_frames; }

/* GPU path: a picture the CPU wrote straight into RDRAM (no display list: DK64's
 * "Expansion Pak not installed", some boot and error screens) never reaches GL. After 30
 * video interrupts without a GL picture, show the VI framebuffer if its contents changed. */
#ifndef N64_CPU_PICTURE
#define N64_CPU_PICTURE 0   /* off by default since the 362b9e8c device failure (see the Makefile) */
#endif
static unsigned gl_idle_vis;
static uint32_t fb_sum = 1u;
static void gpu_cpu_picture(void)
{
    const uint32_t *r = g_dev.vi.regs;
    unsigned start = r[VI_ORIGIN_REG] & 0xfffffcu;
    if ((r[VI_STATUS_REG] & 3u) < 2u || start >= RAM_BYTES) return;
    uint32_t sum = 0, any = 0, span = RAM_BYTES - start < 320u * 240u * 4u ? RAM_BYTES - start : 320u * 240u * 4u;
    for (uint32_t o = 0; o + 4u <= span; o += span / 256u & ~3u ? span / 256u & ~3u : 4u) {
        uint32_t w = *(const uint32_t *)(ram + start + o); sum = sum * 31u + w; any |= w;
    }
    if (!any || sum == fb_sum) return;   /* blank or unchanged: keep the last GL picture */
    fb_sum = sum; scan_picture();
}

/* ---------------- coroutine ---------------- */
static uint32_t app_sp, emu_sp;
static int emu_state;   /* 0 none, 1 running, 2 finished */

/* save r3-r11, lr, d8-d15 on this stack, keep sp in *from, continue on 'to' */
__attribute__((naked, noinline)) static void coro_switch(uint32_t *from, uint32_t to)
{
    __asm__ volatile(
        "push {r3-r11, lr}\n"
        "vpush {d8-d15}\n"
        "str sp, [r0]\n"
        "mov sp, r1\n"
        "vpop {d8-d15}\n"
        "pop {r3-r11, pc}\n");
}

static void back_to_app(void) { coro_switch(&emu_sp, app_sp); }

void nano_mupen_exit(int code)
{
    nano_log("core exit %d pc %08x", code, (unsigned)n64_pc());
    if (!n64_error) n64_error = 6;
    emu_state = 2;
    for (;;) back_to_app();
}

static void emu_entry(void)
{
    g_EmulatorRunning = 1;
    poweron_device(&g_dev);
    pif_bootrom_hle_execute(&g_dev.r4300);
    run_device(&g_dev);
    nano_log("core stopped");
    if (!n64_error) n64_error = 7;
    emu_state = 2;
    for (;;) back_to_app();
}

/* MIPS count cycles run and cycles the dynarec skipped in idle loops (Debug line 2: "mc") */
uint32_t n64_cyc_total, n64_cyc_idle;
static uint32_t cyc_last_count, cyc_last_idle;
void new_vi(void)
{
    uint32_t t0 = n64_usec();
    {   uint32_t c = r4300_cp0_regs(&g_dev.r4300.cp0)[CP0_COUNT_REG], i = g_dev.r4300.new_dynarec_hot_state.nano_idle_cycles;
        n64_cyc_total += c - cyc_last_count; n64_cyc_idle += i - cyc_last_idle;
        cyc_last_count = c; cyc_last_idle = i; }
#ifdef N64_BLKMAP
    { extern void n64_dyn_probe(unsigned); n64_dyn_probe(0x802b8018u); }
#endif
#if N64_MK64_NOAUDIO
    if (n64_mk64_noaudio == 1 && n64_frames >= 60u) mk64_noaudio_patch();
#endif
    if (n64_gpu) {
        unsigned p = n64_pictures;
        ++n64_frames; nano_gl_vi();
        if (nano_gl_failed) n64_gpu = 0;   /* GPU trouble: the software RDP (rokuyon) takes over */
        else if (n64_pictures != p) gl_idle_vis = 0, fb_sum = 1u;
        else if (N64_CPU_PICTURE && ++gl_idle_vis >= 30u) gpu_cpu_picture();
    } else scanout();
    n64_us_vi += n64_usec() - t0;
    back_to_app();
}
void new_frame(void) { ++n64_gfx_tasks; }

/* ---------------- the rest the core links against ---------------- */
savestates_job savestates_get_job(void) { return savestates_job_nothing; }
void savestates_set_job(savestates_job j, savestates_type t, const char *fn) { (void)j; (void)t; (void)fn; }
int savestates_load(void) { return 0; }
int savestates_save(void) { return 0; }

/* ---------------- app interface ---------------- */
static int is_pal_code(uint8_t c)
{
    switch (c) {
    case 'D': case 'F': case 'H': case 'I': case 'L': case 'P':
    case 'S': case 'U': case 'W': case 'X': case 'Y': case 'Z': return 1;
    default: return 0;
    }
}
int n64_pal(void) { return is_pal_code(((const uint8_t *)rom_head)[0x3e ^ S8]); }

void n64_keys(unsigned buttons, int x, int y)
{
    /* app: N64 word (A = 0x8000 ... C-right = 0x0001); core: its bytes swapped, stick above */
    uint32_t b = ((buttons >> 8) & 0xff) | ((buttons & 0xff) << 8);
    pad_input = b | ((uint32_t)(uint8_t)(int8_t)x << 16) | ((uint32_t)(uint8_t)(int8_t)y << 24);
}

int n64_open(void)
{
    rom_bytes = n64_cart_size();
    if (rom_bytes < 4096 || rom_bytes > 64u << 20 || !pages || !core_blocks()) return 0;
    for (unsigned i = 0; i < 0x1000; i += 4) rom_head[i / 4] = nano_rom_word(i);
    if (rom_head[0] != 0x80371240u) return 0;
    n64_frames = n64_pictures = n64_gfx_tasks = 0;
    n64_us_rsp = n64_us_rdp = n64_us_vi = 0;
    n64_cyc_total = n64_cyc_idle = cyc_last_count = cyc_last_idle = 0;
    if (!n64_usec) n64_usec = no_clock;
    n64_bank_count = RAM_BYTES / 65536;

    /* header and settings, as rom.c does for a cartridge it does not know */
    uint8_t *h = (uint8_t *)&ROM_HEADER;
    for (unsigned i = 0; i < sizeof ROM_HEADER; ++i) h[i] = ((const uint8_t *)rom_head)[i ^ S8];
    memset(&ROM_PARAMS, 0, sizeof ROM_PARAMS);
    memset(&ROM_SETTINGS, 0, sizeof ROM_SETTINGS);
    ROM_PARAMS.systemtype = n64_pal() ? SYSTEM_PAL : SYSTEM_NTSC;
    ROM_SETTINGS.savetype = SAVETYPE_EEPROM_4K;   /* the EEPROM's size: eep16 below */
    ROM_SETTINGS.countperop = 2;
#if N64_MK64_NOAUDIO
    n64_mk64_noaudio = memcmp(ROM_HEADER.Name, "MARIOKART64", 11) == 0 && ((const uint8_t *)rom_head)[0x3e ^ S8] == 'E'
                       && rom_head[0x10 / 4] == 0x3e5055b6u;
#endif
    {   /* dynarec: link branches to dirty-list blocks (new_dynarec.c N64_DYN_LINK_DIRTY); Mario Kart 64 only for now */
        extern unsigned nano_dyn_link_dirty;
        nano_dyn_link_dirty = memcmp(ROM_HEADER.Name, "MARIOKART64", 11) == 0;
    }
    ROM_SETTINGS.sidmaduration = 0x900;
    ROM_SETTINGS.aidmamodifier = 100;
    g_rom_size = (int)rom_bytes;

    memset(ram, 0, RAM_BYTES);
    memset(sp_mem, 0, sizeof sp_mem);
    memset(pif_mem, 0, sizeof pif_mem);
    memset(saves, 0xff, SAVE_BYTES);
    save_used = 0;
    int eep16 = 0;
    for (unsigned i = 0; i < sizeof eeprom16 / sizeof eeprom16[0]; ++i)
        if (rom_head[4] == eeprom16[i][0] && rom_head[5] == eeprom16[i][1]) eep16 = 1;
    eep_st.data = saves; eep_st.size = eep16 ? 0x800 : 0x200;
    sra_st.data = saves + 0x800; sra_st.size = 0x8000;
    fla_st.data = saves + 0x8800; fla_st.size = 0x20000;
    pak_st.data = saves + 0x28800; pak_st.size = MEMPAK_SIZE;
    static const uint32_t pak_serial[6] = { 0x4e414e4fu, 1, 2, 3, 4, 5 };
    format_mempak(pak_st.data, pak_serial, DEFAULT_MEMPAK_DEVICEID, DEFAULT_MEMPAK_BANKS, DEFAULT_MEMPAK_VERSION);
    init_mempak(&pak, &pak_st, &istorage);

    memset(&gfx, 0, sizeof gfx); memset(&audio, 0, sizeof audio);
    memset(&input, 0, sizeof input); memset(&rsp, 0, sizeof rsp);
    gfx.processRDPList = gfx_rdp_list;
    gfx.updateScreen = gfx_nothing;
    gfx.viStatusChanged = gfx_nothing;
    gfx.viWidthChanged = gfx_nothing;
    rsp.doRspCycles = rsp_cycles_timed;
    memset(Controls, 0, sizeof Controls);

    void *jbds[PIF_CHANNELS_COUNT];
    const struct joybus_device_interface *ijbds[PIF_CHANNELS_COUNT];
    memset(jbds, 0, sizeof jbds); memset(ijbds, 0, sizeof ijbds);
    for (unsigned i = 0; i < GAME_CONTROLLERS_COUNT; ++i) {
        init_game_controller(&g_dev.controllers[i], &g_standard_controller_flavor,
                             NULL, &icin, i == 0 ? &pak : NULL, i == 0 ? &g_imempak : NULL);
        if (i == 0) { jbds[i] = &g_dev.controllers[i]; ijbds[i] = &g_ijoybus_device_controller; }
    }
    for (unsigned i = GAME_CONTROLLERS_COUNT; i < PIF_CHANNELS_COUNT; ++i) {
        jbds[i] = &g_dev.cart; ijbds[i] = &g_ijoybus_device_cart;
    }

    g_dev.r4300.extra_memory = (unsigned char *)(((uintptr_t)tc_raw + 4095) & ~(uintptr_t)4095);
    init_device(&g_dev, NULL,
                2 /* dynarec */, ROM_SETTINGS.countperop, 0, 0, 0, 0xa4000040,
                NULL, &iaout, ROM_SETTINGS.aidmamodifier / 100.0f,
                ROM_SETTINGS.sidmaduration,
                RAM_BYTES,
                jbds, ijbds,
                vi_clock_from_tv_standard(ROM_PARAMS.systemtype),
                vi_expected_refresh_rate_from_tv_standard(ROM_PARAMS.systemtype),
                NULL, &iclock,
                rom_bytes,
                eep16 ? JDT_EEPROM_16K : JDT_EEPROM_4K, &eep_st, &istorage,
                MX29L1100_ID, &fla_st, &istorage,
                &sra_st, &istorage,
                NULL, NULL, 0, NULL, NULL);
    g_dev.r4300.extra_memory = (unsigned char *)(((uintptr_t)tc_raw + 4095) & ~(uintptr_t)4095);

    nano_rdp_dram = ram; nano_rdp_dram_size = RAM_BYTES; nano_rdp_spmem = (uint8_t *)sp_mem;
    nano_rdp_reset();
    RSP_INFO ri;
    memset(&ri, 0, sizeof ri);
    ri.RDRAM = ram;
    ri.DMEM = (unsigned char *)sp_mem;
    ri.IMEM = (unsigned char *)sp_mem + 0x1000;
    ri.MI_INTR_REG = &g_dev.mi.regs[MI_INTR_REG];
    ri.SP_MEM_ADDR_REG = &g_dev.sp.regs[SP_MEM_ADDR_REG];
    ri.SP_DRAM_ADDR_REG = &g_dev.sp.regs[SP_DRAM_ADDR_REG];
    ri.SP_RD_LEN_REG = &g_dev.sp.regs[SP_RD_LEN_REG];
    ri.SP_WR_LEN_REG = &g_dev.sp.regs[SP_WR_LEN_REG];
    ri.SP_STATUS_REG = &g_dev.sp.regs[SP_STATUS_REG];
    ri.SP_DMA_FULL_REG = &g_dev.sp.regs[SP_DMA_FULL_REG];
    ri.SP_DMA_BUSY_REG = &g_dev.sp.regs[SP_DMA_BUSY_REG];
    ri.SP_PC_REG = &g_dev.sp.regs2[SP_PC_REG];
    ri.SP_SEMAPHORE_REG = &g_dev.sp.regs[SP_SEMAPHORE_REG];
    ri.DPC_START_REG = &g_dev.dp.dpc_regs[DPC_START_REG];
    ri.DPC_END_REG = &g_dev.dp.dpc_regs[DPC_END_REG];
    ri.DPC_CURRENT_REG = &g_dev.dp.dpc_regs[DPC_CURRENT_REG];
    ri.DPC_STATUS_REG = &g_dev.dp.dpc_regs[DPC_STATUS_REG];
    ri.DPC_CLOCK_REG = &g_dev.dp.dpc_regs[DPC_CLOCK_REG];
    ri.DPC_BUFBUSY_REG = &g_dev.dp.dpc_regs[DPC_BUFBUSY_REG];
    ri.DPC_PIPEBUSY_REG = &g_dev.dp.dpc_regs[DPC_PIPEBUSY_REG];
    ri.DPC_TMEM_REG = &g_dev.dp.dpc_regs[DPC_TMEM_REG];
    ri.CheckInterrupts = check_interrupts;
    ri.ProcessRdpList = gfx_rdp_list;
    nano_rsp_init(ri, RAM_BYTES - 1);
    if (n64_gpu) {
        /* HLE graphics on the MBX (gles2n64); the order is gles2n64's N64Regs */
        uint32_t *regs[23];
        regs[0] = &g_dev.mi.regs[MI_INTR_REG];
        for (int i = 0; i < 8; ++i) regs[1 + i] = &g_dev.dp.dpc_regs[DPC_START_REG + i];
        for (int i = 0; i < 14; ++i) regs[9 + i] = &g_dev.vi.regs[VI_STATUS_REG + i];
        n64_gpu_rc = nano_gl_open(ram, (uint8_t *)sp_mem, (uint8_t *)sp_mem + 0x1000, regs,
                                  (uint8_t *)&ROM_HEADER, n64_lcd_back);
        if (n64_gpu_rc < 1) n64_gpu = 0;
    }

    /* the core's stack: first switch "returns" into emu_entry */
    uint32_t *top = (uint32_t *)(((uintptr_t)stack_raw + STACK_BYTES) & ~(uintptr_t)7);
    top -= 10;                    /* r3-r11, lr */
    memset(top, 0, 10 * 4);
    top[9] = (uint32_t)(uintptr_t)emu_entry;
    top -= 16;                    /* d8-d15 */
    memset(top, 0, 16 * 4);
    emu_sp = (uint32_t)(uintptr_t)top;
    emu_state = 1;
    return !n64_error;
}

void n64_step(unsigned cycles)
{
    (void)cycles;
    if (emu_state != 1 || n64_error) return;
    coro_switch(&app_sp, emu_sp);
}

void n64_close(void)
{
    emu_state = 0;          /* the core's stack is simply dropped */
    if (pages) {
        for (unsigned i = 0; i < npages; ++i) if (pages[i]) n64_free(pages[i]);
        n64_free(pages); pages = NULL;
    }
    if (ring) { n64_free(ring); ring = NULL; }
    loaded = 0; last_page = ~0u;
    if (tc_raw) { n64_free(tc_raw); tc_raw = NULL; }
    if (ram_raw) { n64_free(ram_raw); ram_raw = NULL; }
    if (n64_ram_ext && ram == n64_ram_ext) {
        /* the alias must not keep dirty lines: write back and drop them all */
        for (uintptr_t l = (uintptr_t)ram; l < (uintptr_t)ram + RAM_BYTES; l += 32u) __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" : : "r"(l) : "memory");
        __asm__ volatile("dsb" : : : "memory");
    }
    ram = NULL;
    if (stack_raw) { n64_free(stack_raw); stack_raw = NULL; }
    if (saves) { n64_free(saves); saves = NULL; }
    n64_bank_count = 0;
}

unsigned n64_emumode(void) { return g_dev.r4300.emumode; }   /* 2 dynarec, 1 cached interpreter, 0 pure interpreter */
uint32_t n64_pc(void) { return (uint32_t)g_dev.r4300.new_dynarec_hot_state.pcaddr; }
int n64_rsp_running(void) { return !(g_dev.sp.regs[SP_STATUS_REG] & 1); }

/* no clock in the core: a fixed time (r4300 seeds with it) */
time_t time(time_t *t) { if (t) *t = 946684800; return 946684800; }

/* the cartridge clock asks for the date: a fixed one, no time zones */
struct tm *localtime(const time_t *t)
{
    static struct tm tm;
    (void)t;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = 100; tm.tm_mday = 1; tm.tm_wday = 6;
    return &tm;
}

/* The four kinds of save, as mupen64plus and Project64 keep them in files: 0 EEPROM (always 2 KiB),
 * 1 SRAM, 2 flash, 3 Controller Pak. 0 bytes until the game writes one or a file was read. */
uint8_t *n64_save(unsigned kind, uint32_t loaded, uint32_t *size)
{
    static const uint32_t at[4] = { 0, 0x800, 0x8800, 0x28800 }, bytes[4] = { 0x800, 0x8000, 0x20000, 0x8000 };
    *size = saves && (loaded || (save_used >> kind & 1u)) ? bytes[kind] : 0;
    return saves + at[kind];
}
