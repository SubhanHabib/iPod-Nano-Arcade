/* NanoOS boot: a NanoApps app that loads /Apps/NanoOS/kernel.bin and hands the
 * CPU to it at 0x08000000 with the MMU and caches off.
 *
 * The takeover (svc #70 selector-7 escalation stub, set/way D-cache clean,
 * MMU off, copy and jump) follows nfzerox's open iOS-on-iPod-nano chainloader
 * (n31/chainloader, apps/ios/ios.c), which boots XNU the same way.
 *
 * The N7 handoff block at 0x22009000 is cleared, so NanoOS takes its own
 * route to a game: it mounts the disk and loads /Apps/Data/Game/game.bin
 * (or /Apps/NanoOS/game.bin) itself. StockOS in the NanoOS menu resets back
 * to the normal iPod OS.
 *
 * Screen: one dark loading screen (console name, "Loading...", a centred
 * progress bar). The launcher fills the bar to 40 %; the NanoOS kernel
 * carries on from 40 % to 100 % in the same style. On an error the bar is
 * replaced by the fail() text. Each launch saves the previous run's report
 * (if any), checks it reached the disk, and boots in the same launch.
 */
#include "hb_sdk.h"
#include "saves.h"
#include "hb_heap.h"
#include "hb_gl_surface.h"
#include "gl.h"

#define CL_JT_ADDR     0x08917714u            /* RetailOS svc #70 service jump table */
#define CL_SEL7_SLOT   (CL_JT_ADDR + 7u * 4u)
#define CL_CALL_MAGIC  0x31424352u
#define KERNEL_DST     0x08000000u
#define KERNEL_MAX     (2u << 20)
#define PRIV_STACK     0x0be6fff0u            /* outside kernel image/bss and the game window */
#define N7_HANDOFF     0x22009000u
#define N7_MAGIC       0x4c43374eu            /* "N7CL" */
#define NBOOT_MAGIC    0x444c474eu            /* "NGLD" */
#define MM_STAGE       0x08800000u            /* above NanoOS image + bss */
#define MM_GAME        0x0b000000u
#define MM_GAME_END    0x0ba00000u
#define GAME_MAX       (2u << 20)

struct nboot_game {                           /* NanoOS gameabi.h, version 1 */
    uint32_t magic, version, size, nchunks;
    struct { uint32_t addr, len; } chunk[64];
};
static struct nboot_game s_nboot __attribute__((aligned(32)));
static volatile uint32_t s_have_game;

static const uint32_t k_cld_stub[11] = {
    0xe59f2018u, 0xe1510002u, 0x159ff014u, 0xe92d4008u,
    0xe59f3010u, 0xe12fff33u, 0xe8bd4008u, 0xe12fff1eu,
    CL_CALL_MAGIC, 0u, 0u,
};
static uint32_t s_svc_stub[16] __attribute__((aligned(32)));
static volatile uint32_t s_kbuf, s_ksize;
static int s_stage;
static const char *s_err;              /* fail() text, shown instead of the progress bar */
static int s_progress;                 /* 0..40: the launcher's share of the bar */

#ifndef CONSOLE_NAME
#define CONSOLE_NAME "NanoOS"
#endif

/* Loading screen, drawn as one RGB565 texture shown 1:1 (the textured-quad
 * path the Pocket Casts launcher uses on the device). The NanoOS kernel's own
 * loading screen continues from 40 % with the same colours and geometry. */
#ifndef LS_BG                          /* Arcade: -DLS_BG=0x0b0b0du ... (its black start screen) */
#define LS_BG      0x101418u           /* background */
#endif
#ifndef LS_TEXT
#define LS_TEXT    0xe8ebefu           /* console name */
#endif
#ifndef LS_DIM
#define LS_DIM     0xa3acb7u           /* "Loading..." */
#endif
#ifndef LS_TRACK
#define LS_TRACK   0x262d36u           /* empty bar */
#endif
#ifndef LS_FILL
#define LS_FILL    0x4a90d9u           /* filled bar (mid accent blue) */
#endif
#define LS_ERR     0xff8a80u           /* error text */
#ifdef ARCADE_SPLASH
/* Arcade: the front end's start screen (its tile, joystick and "Arcade", arcade_splash.h,
 * made by arcade-nanoos/tools/mksplash.c) with its bar. The kernel shows the same picture
 * and carries the bar on; the front end then draws it again and finishes the bar. The
 * texture covers screen rows SPLASH_Y0..SPLASH_Y0+TEX_H-1 of the 240x432 portrait screen. */
#include "../.deps/NanoOS/src/arcade_splash.h"
#define TEX_W      256
#define TEX_H      256
#define BAR_W      160                 /* x 40..200 on the 240 wide screen: the kernel's pbar() */
#define BAR_H      5
#define BAR_ROW    (SPLASH_BAR_Y - SPLASH_Y0)
#define TEX_X0     ((TEX_W - SPLASH_W) / 2)   /* texture column of screen column 0 */
#else
#define TEX_W      256
#define TEX_H      96
#define BAR_W      176                 /* bar: BAR_W x BAR_H, centred on the screen */
#define BAR_H      6
#define BAR_ROW    45                  /* texture rows BAR_ROW..BAR_ROW+BAR_H-1 */
#define BAR_MID    48                  /* texture row placed at the screen centre */
#endif
static uint16_t s_tex[TEX_W * TEX_H] __attribute__((aligned(32)));
static GLuint s_texid;
static int s_tex_key = -1;             /* progress (or 1000 + error) s_tex was built for */

/* Breadcrumbs: NanoOS report mirrors (src/report.h). They survive the WDT
 * reset, so the next launch exports them to /Apps/Data/NanoOS/report.txt. */
#define RPT_DATA      0x1000u
#define RPT_MIR_SIZE  0x4000u
#define RPT_MAGIC0    0x5258424du
#define RPT_MAGIC1    0x00315450u
struct rpt_hdr { uint32_t magic[2], slot_size, id[5], len[5], sum[5], hdr_sum; };
static const uint32_t k_mir[6] = { 0x0af60000u, 0x0acb0000u, 0x0a0d0000u, 0x0a300000u, 0x0ba00000u, 0x0be60000u };
static uint32_t rsum(const volatile void *p, uint32_t n)
{
    const volatile uint8_t *b = (const volatile uint8_t *)p;
    uint32_t s = 0x811c9dc5u;
    while (n--) s = (s ^ *b++) * 16777619u;
    return s;
}
static int mir_valid(uint32_t base)
{
    volatile struct rpt_hdr *h = (volatile struct rpt_hdr *)base;
    uint32_t n = h->len[4];
    return h->magic[0] == RPT_MAGIC0 && h->magic[1] == RPT_MAGIC1 && h->slot_size == RPT_MIR_SIZE &&
           n && n <= RPT_MIR_SIZE && h->hdr_sum == rsum(h, __builtin_offsetof(struct rpt_hdr, hdr_sum)) &&
           h->sum[4] == rsum((const volatile void *)(base + RPT_DATA), n);
}
static int overlaps(uint32_t base, uint32_t a, uint32_t len)
{
    return len && base < a + len && a < base + RPT_DATA + RPT_MIR_SIZE;
}
/* MMU off only: writes text to every mirror clear of the kernel and game buffers */
static void crumb_write(const char *t, uint32_t n)
{
    for (unsigned m = 0; m < 6u; m++) {
        uint32_t b = k_mir[m];
        if (overlaps(b, s_kbuf, s_ksize) || overlaps(b, KERNEL_DST, s_ksize)) continue;
        if (s_have_game && overlaps(b, s_nboot.chunk[0].addr, s_nboot.chunk[0].len)) continue;
        if (overlaps(b, (uint32_t)(uintptr_t)&s_nboot, sizeof s_nboot)) continue;
        volatile struct rpt_hdr *h = (volatile struct rpt_hdr *)b;
        volatile char *d = (volatile char *)(b + RPT_DATA);
        for (unsigned i = 0; i < sizeof *h / 4u; i++) ((volatile uint32_t *)h)[i] = 0u;
        for (uint32_t i = 0; i < n; i++) d[i] = t[i];
        h->slot_size = RPT_MIR_SIZE; h->id[4] = 80u; h->len[4] = n; h->sum[4] = rsum(t, n);
        h->magic[0] = RPT_MAGIC0; h->magic[1] = RPT_MAGIC1;
        h->hdr_sum = rsum(h, __builtin_offsetof(struct rpt_hdr, hdr_sum));
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
/* crash-proof progress: a new small file per step, numbered per launch */
static char s_launch = '0';
static void mark(const char *step)
{
    char path[48] = "/Apps/NanoOS/L0-";
    unsigned n = 16;
    path[14] = s_launch;
    while (*step && n < sizeof path - 5u) path[n++] = *step++;
    path[n++] = '.'; path[n++] = 't'; path[n++] = 'x'; path[n++] = 't'; path[n] = 0;
    hb_fs_write(path, "ok\n", 3u);
}
static void launch_begin(void)
{
    char c = '0';
    if (hb_fs_read("/Apps/NanoOS/launches.txt", &c, 1u) != 1u || c < '0' || c > '8') c = '0';
    s_launch = (char)(c + 1);
    hb_fs_write("/Apps/NanoOS/launches.txt", &s_launch, 1u);
}
/* the previous boot's crumbs and the game's progress: every valid mirror
 * (identical copies once), saved before this launch allocates anything.
 * report.txt is read back and compared before the mirrors are invalidated;
 * the launch then carries on booting (hb_fs_write truncates, syncs and closes
 * the file, and the L<n>-5-svc-call mark written just before the takeover has
 * always survived it, so a verified file is on disk before the OS goes away). */
static int s_saved_report;
static int report_verified(const char *path, const char *data, uint32_t n)
{
    /* s_tex (TEX_W*TEX_H*2 bytes) doubles as the read-back buffer: no texture is
     * built from it until the next draw, which rebuilds it (s_tex_key = -1). */
    char *back = (char *)s_tex;
    s_tex_key = -1;
    if (n > sizeof s_tex || hb_fs_size(path) != n) return 0;
    if (hb_fs_read(path, back, n) != n) return 0;
    for (uint32_t i = 0; i < n; i++) if (back[i] != data[i]) return 0;
    return 1;
}
static void export_report(void)
{
    static char copy[2u * RPT_MIR_SIZE + 64u];
    uint32_t n = 0, sums[6], ns = 0;
    static const char *const mk[6] = { "2-read-mirror0", "2-read-mirror1", "2-read-mirror2",
                                       "2-read-mirror3", "2-read-mirror4", "2-read-mirror5" };
    for (unsigned m = 0; m < 6u; m++) {
        mark(mk[m]);
        if (!mir_valid(k_mir[m])) continue;
        volatile struct rpt_hdr *h = (volatile struct rpt_hdr *)k_mir[m];
        uint32_t len = h->len[4], dup = 0;
        for (uint32_t i = 0; i < ns; i++) if (sums[i] == h->sum[4]) dup = 1;
        if (dup || n + len + 32u > sizeof copy) continue;
        sums[ns++] = h->sum[4];
        const char *hd = "=== mirror ";
        while (*hd) copy[n++] = *hd++;
        copy[n++] = (char)('0' + m); copy[n++] = '\n';
        for (uint32_t i = 0; i < len; i++) copy[n++] = ((volatile char *)(k_mir[m] + RPT_DATA))[i];
        if (copy[n - 1] != '\n') copy[n++] = '\n';
    }
    hb_fs_mkdir("/Apps/Data/NanoOS");
    if (!n) { hb_fs_write("/Apps/Data/NanoOS/report-none.txt", "no breadcrumbs found\n", 21u); return; }
    static const char rp[] = "/Apps/Data/NanoOS/report.txt";
    for (unsigned tries = 0; tries < 2u && !s_saved_report; tries++)
        if (hb_fs_write(rp, copy, n) && report_verified(rp, copy, n)) s_saved_report = 1;
    if (!s_saved_report) { mark("3-report-unverified"); return; }   /* mirrors kept */
    for (unsigned m = 0; m < 6u; m++)
        if (mir_valid(k_mir[m])) ((volatile struct rpt_hdr *)k_mir[m])->magic[0] = 0u;
    mark("3-report-verified");
}

static void fail(const char *msg)
{
    uint32_t n = 0;
    while (msg[n]) n++;
    hb_fs_write("/Apps/NanoOS/boot-error.txt", msg, n);
    s_err = msg;
}

__attribute__((noinline))
static void cl_flush_range(uint32_t addr, uint32_t size)
{
    register uint32_t sel __asm__("r12") = 7;
    register uint32_t a   __asm__("r0")  = addr;
    register uint32_t s   __asm__("r1")  = size;
    __asm__ volatile("svc #70" : "+r"(sel), "+r"(a), "+r"(s) :: "r2", "r3", "cc", "memory");
}

static void cl_dcache_flush_all(void)
{
    uint32_t clidr;
    __asm__ volatile("mrc p15, 1, %0, c0, c0, 1" : "=r"(clidr));
    uint32_t loc = (clidr >> 21) & 7u;
    for (uint32_t lvl = 0; lvl < loc; lvl++) {
        uint32_t type = (clidr >> (lvl * 3u)) & 7u;
        if (type != 2u && type != 3u && type != 4u) continue;
        __asm__ volatile("mcr p15, 2, %0, c0, c0, 0" :: "r"(lvl << 1));
        __asm__ volatile("isb" ::: "memory");
        uint32_t ccsidr;
        __asm__ volatile("mrc p15, 1, %0, c0, c0, 0" : "=r"(ccsidr));
        uint32_t lsz = (ccsidr & 7u) + 4u;
        uint32_t nsets = ((ccsidr >> 13) & 0x7fffu) + 1u;
        uint32_t nways = ((ccsidr >> 3) & 0x3ffu) + 1u;
        uint32_t wsh = 0, v = nways - 1u;
        while (v) { wsh++; v >>= 1; }
        wsh = 32u - wsh;
        for (uint32_t s = 0; s < nsets; s++)
            for (uint32_t w = 0; w < nways; w++)
                __asm__ volatile("mcr p15, 0, %0, c7, c14, 2"
                                 :: "r"((lvl << 1) | (s << lsz) | (w << wsh)));
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

__attribute__((noinline))
static uint32_t cl_svc7_call(uint32_t magic)
{
    register uint32_t sel __asm__("r12") = 7;
    register uint32_t a   __asm__("r0")  = 0;
    register uint32_t m   __asm__("r1")  = magic;
    __asm__ volatile("svc #70" : "+r"(sel), "+r"(a), "+r"(m) :: "r2", "r3", "cc", "memory");
    return a;
}

/* Runs in SVC mode on the private stack. Never returns. */
__attribute__((used, noinline, noreturn))
static void takeover_on_priv_stack(void)
{
    const uint32_t src = s_kbuf, size = s_ksize;
    uint32_t cp;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(cp));
    cp &= ~(3u << 30);                                   /* allow D16-D31 / NEON */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 2\n\tisb" :: "r"(cp) : "memory");

    cl_dcache_flush_all();
    uint32_t sctlr;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
    sctlr &= ~(1u | (1u << 2) | (1u << 12));             /* MMU, D-cache, I-cache off */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0\n\tdsb sy\n\tisb\n\t"
                     "mcr p15, 0, %1, c7, c5, 0\n\tmcr p15, 0, %1, c7, c5, 6\n\tisb"
                     :: "r"(sctlr), "r"(0) : "memory");

    static const char c1[] = "boot: takeover in SVC, MMU off\n";
    crumb_write(c1, sizeof c1 - 1u);
    *(volatile uint32_t *)0x38e00014u = 0xffffffffu;    /* VIC0 INTENCLEAR */
    *(volatile uint32_t *)0x38e01014u = 0xffffffffu;    /* VIC1 INTENCLEAR */
    *(volatile uint32_t *)0x38400804u |= 2u;           /* USB device soft-disconnect */
    *(volatile uint32_t *)0x38a00000u = 1u;            /* NAND controller: deselect */
    *(volatile uint32_t *)0x38a00048u = 0xffffffffu;   /* clear NAND status */
    *(volatile uint32_t *)0x38a00014u = 0u;
    *(volatile uint32_t *)0x38a00024u = 0u;
    *(volatile uint32_t *)0x38a00028u = 0u;
    volatile uint32_t *h = (volatile uint32_t *)N7_HANDOFF;
    for (unsigned i = 0; i < 8; i++) h[i] = 0u;
    if (s_have_game) {                                   /* game.bin already in RAM, like NanoOSLoader */
        h[0] = N7_MAGIC; h[1] = 1u;
        h[5] = (uint32_t)(uintptr_t)&s_nboot;
        h[6] = sizeof s_nboot;
    }
    __asm__ volatile("dsb sy" ::: "memory");

    volatile uint32_t *d = (volatile uint32_t *)KERNEL_DST;
    const volatile uint32_t *s = (const volatile uint32_t *)src;
    for (uint32_t i = 0; i < (size + 3u) / 4u; i++) d[i] = s[i];
    static const char c2[] = "boot: takeover in SVC, MMU off\nboot: kernel copied, jumping\n";
    crumb_write(c2, sizeof c2 - 1u);
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
    ((void (*)(void))KERNEL_DST)();                      /* ARM entry (bit 0 clear) */
    __builtin_unreachable();
}

__attribute__((naked, used, noinline))
static void takeover(void)
{
    __asm__ volatile(
        "cpsid if\n\t"
        "ldr r0, =0x0be6fff0\n\t"
        "mov sp, r0\n\t"
        "b takeover_on_priv_stack\n\t"
        ".ltorg\n\t");
}

static void boot_now(void)
{
    uint32_t orig = *(volatile uint32_t *)CL_SEL7_SLOT;
    for (unsigned i = 0; i < 11u; i++) s_svc_stub[i] = k_cld_stub[i];
    s_svc_stub[9] = orig;
    s_svc_stub[10] = ((uint32_t)(uintptr_t)takeover) | 1u;
    cl_flush_range((uint32_t)(uintptr_t)s_svc_stub, sizeof s_svc_stub);
    cl_flush_range(s_kbuf, s_ksize);
    if (s_have_game) {
        cl_flush_range((uint32_t)(uintptr_t)&s_nboot, sizeof s_nboot);
        cl_flush_range(s_nboot.chunk[0].addr, s_nboot.chunk[0].len);
    }
    mark("5-svc-call");
    *(volatile uint32_t *)CL_SEL7_SLOT = (uint32_t)(uintptr_t)s_svc_stub;
    cl_flush_range(CL_SEL7_SLOT & ~31u, 32u);
    (void)cl_svc7_call(CL_CALL_MAGIC);
    /* Only reached if the escalation did not happen. */
    *(volatile uint32_t *)CL_SEL7_SLOT = orig;
    fail("NanoOS: CPU handoff failed.\n");
}

static const char *prepare_kernel(void)
{
#ifndef KERNEL_PATH   /* Arcade carries its own kernel: -DKERNEL_PATH='"/Apps/Data/Arcade/kernel.bin"' */
#define KERNEL_PATH "/Apps/NanoOS/kernel.bin"
#endif
    static const char *const paths[] = { KERNEL_PATH, "/NanoOS/kernel.bin" };
    uint32_t size = 0;
    const char *path = 0;
    for (unsigned i = 0; i < 2 && !size; i++) { path = paths[i]; size = hb_fs_size(path); }
    if (size < 1024u || size > KERNEL_MAX) return "NanoOS: " KERNEL_PATH "\nis missing or the wrong size.";
    uint8_t *buf = (uint8_t *)hb_os_alloc(size + 32u);
    if (!buf) return "NanoOS: not enough memory\nfor the kernel.";
    uint32_t a = ((uint32_t)(uintptr_t)buf + 31u) & ~31u;
    if (a < KERNEL_DST + size + 64u * 1024u) return "NanoOS: kernel buffer overlaps\nthe load address. Try again\nafter a reboot.";
    if ((uint32_t)(uintptr_t)&takeover_on_priv_stack < KERNEL_DST + size + 64u * 1024u)
        return "NanoOS: app code overlaps\nthe load address.";
    if (hb_fs_read_chunked(path, (void *)(uintptr_t)a, size) != size) return "NanoOS: could not read kernel.bin.";
    s_kbuf = a;
    s_ksize = size;
    return 0;
}

static const char *prepare_game(void)
{
    /* game.bin into RAM so NanoOS needn't mount the disk to find it */
#ifndef GAME_PATH
#define GAME_PATH "/Apps/Data/Game/game.bin"
#endif
    const char *gp = GAME_PATH;
#ifdef SETTINGS_PATH   /* Arcade: the kernel's save code only writes into a file that already exists
                          (32 KiB, zero-filled), so make it on the first launch; never touch one that exists */
    if (!hb_fs_size(SETTINGS_PATH)) {
        uint32_t *z = (uint32_t *)hb_os_alloc(32768u);
        if (z) { for (unsigned i = 0; i < 32768u / 4u; i++) z[i] = 0; hb_fs_write(SETTINGS_PATH, z, 32768u); }
    }
#endif
    uint32_t gsize = hb_fs_size(gp);
    if (gsize < 64u || gsize > GAME_MAX || (gsize & 3u)) return "NanoOS: " GAME_PATH "\nis missing or the wrong size.";
    uint8_t *gbuf = (uint8_t *)hb_os_alloc(gsize + 32u);
    if (!gbuf) return "NanoOS: not enough memory\nfor game.bin.";
    uint32_t g = ((uint32_t)(uintptr_t)gbuf + 31u) & ~31u;
    if (g < MM_STAGE || (g < MM_GAME_END && g + gsize > MM_GAME)) return "NanoOS: game buffer is in a\nreserved area. Try again.";
    if ((uint32_t)(uintptr_t)&s_nboot < MM_STAGE) return "NanoOS: app data below 0x08800000.";
    if (hb_fs_read_chunked(gp, (void *)(uintptr_t)g, gsize) != gsize) return "NanoOS: could not read game.bin.";
    s_nboot.magic = NBOOT_MAGIC; s_nboot.version = 1u; s_nboot.size = gsize; s_nboot.nchunks = 1u;
    s_nboot.chunk[0].addr = g; s_nboot.chunk[0].len = gsize;
    s_have_game = 1u;
    return 0;
}

/* ---- loading screen ---- */
static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x07e0u) | ((c & 255u) >> 3)); }
static void tex_rect(int x, int y, int w, int h, uint32_t c)
{
    uint16_t v = rgb565(c);
    for (int r = y; r < y + h; r++)
        for (int q = x; q < x + w; q++)
            if (r >= 0 && r < TEX_H && q >= 0 && q < TEX_W) s_tex[r * TEX_W + q] = v;
}
/* n chars of s, centred on the texture, top row y, 8x8 glyphs at scale sc */
static void tex_text(const char *s, int n, int y, int sc, uint32_t c)
{
    uint16_t v = rgb565(c);
    int x = TEX_W / 2 - n * 8 * sc / 2;
    for (int i = 0; i < n; i++, x += 8 * sc) {
        const uint8_t *g = hb_font8x8_glyph(s[i]);
        for (int r = 0; r < 8 * sc; r++) {
            int ty = y + r;
            if (ty < 0 || ty >= TEX_H) continue;
            uint8_t bits = g[r / sc];
            for (int q = 0; q < 8 * sc; q++) {
                int tx = x + q;
                if (tx >= 0 && tx < TEX_W && (bits & (0x80u >> (q / sc)))) s_tex[ty * TEX_W + tx] = v;
            }
        }
    }
}
/* next line of s (stops at '\n'), at most max chars, broken after a space or '/' */
static int line_len(const char *s, int max)
{
    int n = 0, brk = 0;
    while (s[n] && s[n] != '\n' && n < max) { n++; if (s[n - 1] == ' ' || s[n - 1] == '/') brk = n; }
    if (s[n] && s[n] != '\n' && brk) n = brk;
    return n;
}
#ifdef ARCADE_SPLASH
static void build_tex(void)
{
    tex_rect(0, 0, TEX_W, TEX_H, SPLASH_BG);
    int px = 0, row = 0;
    for (unsigned i = 0; i < SPLASH_RUNS && row < TEX_H; ++i) {
        uint32_t w = splash_runs[i];
        uint16_t v = rgb565(w & 0xffffffu);
        for (unsigned n = (w >> 24) + 1; n--;) {
            s_tex[row * TEX_W + TEX_X0 + px] = v;
            if (++px == SPLASH_W) { px = 0; if (++row == TEX_H) break; }
        }
    }
    if (s_err) {                                         /* error text instead of the bar */
        const char *e = s_err;
        int r = BAR_ROW - 8, lines = 0;
        while (*e && lines < 5) {
            int n = line_len(e, 30);
            tex_text(e, n, r, 1, LS_ERR);
            e += n;
            while (*e == ' ' || *e == '\n') e++;
            r += 10; lines++;
        }
        if (lines < 5) tex_text("Press Home to go back.", 22, r + 3, 1, LS_DIM);
        return;
    }
    /* the kernel's pbar(): 5 rows, the first and last one pixel shorter at each end; the
       launcher's 0..40 % is the first 0..20 % of the bar (the kernel shows pct / 2 too) */
    int fw = BAR_W * (s_progress / 2) / 100, x0 = TEX_X0 + 40;
    for (int r = 0; r < BAR_H; ++r) {
        int in = r == 0 || r == BAR_H - 1;
        for (int x = in; x < BAR_W - in; ++x)
            s_tex[(BAR_ROW + r) * TEX_W + x0 + x] = rgb565(x < fw - in ? LS_FILL : LS_TRACK);
    }
}
#else
static void build_tex(void)
{
    tex_rect(0, 0, TEX_W, TEX_H, LS_BG);
    /* console name at 2x, one or two lines, ending just above the bar */
    const char *nm = CONSOLE_NAME;
    int n1 = line_len(nm, 14), y = 20;
    const char *l2 = nm + n1;
    while (*l2 == ' ' || *l2 == '\n') l2++;
    int n2 = line_len(l2, 14);
    while (n1 && nm[n1 - 1] == ' ') n1--;
    if (n2) { tex_text(nm, n1, 0, 2, LS_TEXT); tex_text(l2, n2, y, 2, LS_TEXT); }
    else tex_text(nm, n1, y, 2, LS_TEXT);
    if (s_err) {                                         /* error text instead of the bar */
        const char *e = s_err;
        int row = BAR_ROW - 1, lines = 0;
        while (*e && lines < 5) {
            int n = line_len(e, 30);
            tex_text(e, n, row, 1, LS_ERR);
            e += n;
            while (*e == ' ' || *e == '\n') e++;
            row += 10; lines++;
        }
        if (lines < 5) tex_text("Press Home to go back.", 22, row + 3, 1, LS_DIM);
        return;
    }
    int bx = TEX_W / 2 - BAR_W / 2;
    tex_rect(bx, BAR_ROW, BAR_W, BAR_H, LS_TRACK);
    tex_rect(bx, BAR_ROW, BAR_W * s_progress / 100, BAR_H, LS_FILL);
    tex_text("Loading...", 10, BAR_ROW + BAR_H + 11, 1, LS_DIM);
}
#endif
static void draw_screen(int w, int h)
{
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_DEPTH_TEST);
    glViewport(0, 0, w, h);
    glClearColor(((LS_BG >> 16) & 255) / 255.0f, ((LS_BG >> 8) & 255) / 255.0f, (LS_BG & 255) / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    int key = s_err ? 1000 : s_progress;
    if (key != s_tex_key) {
        build_tex();
        s_tex_key = key;
        if (s_texid) { glDeleteTextures(1, &s_texid); s_texid = 0; }
    }
    if (!s_texid) {
        glGenTextures(1, &s_texid);
        if (!s_texid) return;
        glBindTexture(GL_TEXTURE_2D, s_texid);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, TEX_W, TEX_H, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, s_tex);
    }
    /* 1:1 pixels; texture row BAR_MID on the screen centre; columns cropped to the screen */
    int vw = w < TEX_W ? w : TEX_W;
    GLfloat u0 = (GLfloat)((TEX_W - vw) / 2) / TEX_W, u1 = u0 + (GLfloat)vw / TEX_W;
    static const GLfloat xy[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    GLfloat uv[] = { u0, 1, u1, 1, u0, 0, u1, 0 };
#ifdef ARCADE_SPLASH
    glViewport((w - vw) / 2, h - (h - 432) / 2 - SPLASH_Y0 - TEX_H, vw, TEX_H);
#else
    glViewport((w - vw) / 2, h / 2 - (TEX_H - BAR_MID), vw, TEX_H);
#endif
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity();
    glMatrixMode(GL_MODELVIEW); glPushMatrix(); glLoadIdentity();
    glColor4f(1, 1, 1, 1); glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, s_texid);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableClientState(GL_COLOR_ARRAY); glDisableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, xy); glTexCoordPointer(2, GL_FLOAT, 0, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY); glDisableClientState(GL_VERTEX_ARRAY);
    glBindTexture(GL_TEXTURE_2D, 0); glDisable(GL_TEXTURE_2D);
    glPopMatrix(); glMatrixMode(GL_PROJECTION); glPopMatrix(); glMatrixMode(GL_MODELVIEW);
    glViewport(0, 0, w, h);
}

void gl_app_init(void) { launch_begin(); mark("0-init"); }

/* One step per frame, work first, then the screen for the new progress: while a
 * step blocks, the previous frame (the progress before it) stays on screen. */
enum { ST_SHOW, ST_EXPORT, ST_SETTLE, ST_KERNEL, ST_GAME, ST_BOOT, ST_DONE };
#define SETTLE_FRAMES 6                /* ~0.1 s after a saved report, before the reads */
static int s_step = ST_SHOW, s_wait;

void gl_app_frame(int w, int h, uint32_t frame)
{
    (void)frame;
    const char *err = 0;
    ++s_stage;
    switch (s_step) {
    case ST_SHOW:                                       /* two frames of the screen first */
        if (s_stage == 1) { mark("1-first-frame"); s_progress = 5; }
        else { s_progress = 10; s_step = ST_EXPORT; }
        break;
    case ST_EXPORT:
        export_report(); mark("3-export-done");
        s_progress = 20;
        s_wait = saves_export() || s_saved_report ? SETTLE_FRAMES : 0;   /* before the kernel reads the disk */
        s_step = ST_SETTLE;
        break;
    case ST_SETTLE:
        if (s_wait-- <= 0) s_step = ST_KERNEL;
        break;
    case ST_KERNEL:
        err = prepare_kernel();
        s_progress = 30; s_step = ST_GAME;
        break;
    case ST_GAME:
        err = prepare_game();
        if (!err) mark("4-prepared");
        s_progress = 40; s_step = ST_BOOT;
        break;
    case ST_BOOT:
        s_step = ST_DONE;
        draw_screen(w, h);
        boot_now();                                     /* returns only on failure (fail() called) */
        break;
    default: break;
    }
    if (err) { fail(err); s_step = ST_DONE; }
    draw_screen(w, h);
}
