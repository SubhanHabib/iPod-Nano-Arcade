/* PS1 (PCSX-ReARMed, interpreter + software GPU) on NanoOS: a disc picker,
 * then the game 1:1 (320x240) in landscape with touch controls over it, or
 * 240x180 at the top in portrait (game kit menu: the button by the controls).
 * Home quits back to NanoOS. Memory card 1 is kept in a .mcr file.
 * A report goes to the RAM mirrors (exported by the next NanoOS launch). */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include <stdbool.h>
#include "ps1_core.h"
#include "ps1_gpu.h"
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */
#include "saves.h"

static const struct nanoos_api *A;
/* the peops GPU build defines this (GL capture, off on NanoOS); the unai build does not */
__attribute__((weak)) void nano_gl_flip(void) {}
__attribute__((weak)) uint32_t ps1_drc_bytes, ps1_drc_flushes, ps1_icache_flushes;

/* 512 KB stack (app.ld): the dynarec's new_recompile_block takes 80 KB and LoadState 49 KB;
   the SDK default of 64 KB let them write over PCSX's memory tables below the stack. */
__asm__(".global __app_stack_size\n.set __app_stack_size, 0x80000");

/* ---------- report ---------- */
static char report[8192];
static unsigned used;
static void text(const char *s) { while (*s && used + 1 < sizeof report) report[used++] = *s++; }
static void word(uint32_t x) {
    if (used + 10 >= sizeof report) return;
    for (unsigned i = 0; i < 8; ++i) report[used++] = "0123456789abcdef"[(x >> (28 - i * 4)) & 15u];
    report[used++] = ' ';
}
static void publish(void) { report[used] = 0; rpt_mirror_write_live(report, used, rpt_sum(report, used)); if (A->dcache_clean) A->dcache_clean(); }
static unsigned marks;
static const char *show_name;   /* set while loading: each mark is also drawn on screen */
/* the last LOG_N marks, drawn as a page while loading and on the crash screen,
   so one photo of a stuck screen shows where it stopped */
#define LOG_N 11
static char log_ring[LOG_N][72];
static unsigned log_next;
static const char *log_view[LOG_N + 2];
static int log_page(const char *first, const char *second) {
    int n = 0;
    if (first) log_view[n++] = first;
    if (second) log_view[n++] = second;
    unsigned have = log_next < LOG_N ? log_next : LOG_N;
    for (unsigned i = 0; i < have; ++i) log_view[n++] = log_ring[(log_next - have + i) % LOG_N];
    return n;
}
void ps1_host_mark(const char *s) {
    unsigned k = log_next++ % LOG_N, i = 0;
    while (s[i] && i < sizeof log_ring[0] - 1) { log_ring[k][i] = s[i]; ++i; }
    log_ring[k][i] = 0;
    if (++marks <= 400) { text("\n"); text(s); publish(); }
    if (show_name) ui_lines("PlayStation", log_view, log_page(show_name, 0), 0x0a60ffu);
}

/* ---------- crash screen: CPU faults draw the fault and the last log lines ---------- */
static uint32_t fault_regs[8];   /* kind, pc, spsr, far, fsr, svc sp, svc lr, old vbar */
static void hex8(char *p, uint32_t v) { for (int s = 28; s >= 0; s -= 4) *p++ = "0123456789abcdef"[(v >> s) & 15u]; *p = 0; }
void ps1_fault(void) {
    static char l1[72], l2[72];
    static const char *const kinds[4] = { "?", "data abort", "prefetch abort", "undefined instr" };
    uint32_t *r = fault_regs;
    char *p = l1; const char *k = kinds[r[0] & 3u];
    const char *h = "CRASH "; while (*h) *p++ = *h++; while (*k) *p++ = *k++;
    *p++ = ' '; *p++ = 'p'; *p++ = 'c'; *p++ = ' '; hex8(p, r[1]); p += 8;
    *p++ = ' '; *p++ = 'l'; *p++ = 'r'; *p++ = ' '; hex8(p, r[6]); p += 8; *p = 0;
    p = l2; h = "addr "; while (*h) *p++ = *h++; hex8(p, r[3]); p += 8;
    h = " fsr "; while (*h) *p++ = *h++; hex8(p, r[4]); p += 8;
    h = " sp "; while (*h) *p++ = *h++; hex8(p, r[5]); p += 8; *p = 0;
    text("\n"); text(l1); text("\n"); text(l2); publish();
    int n = log_page(l1, l2);
    /* crash lines first, then the most recent marks: move the two to the end in red */
    const char *a = log_view[0], *b = log_view[1];
    for (int i = 2; i < n; ++i) log_view[i - 2] = log_view[i];
    log_view[n - 2] = a; log_view[n - 1] = b;
    ui_lines("PlayStation crashed", log_view, n, 0xd01010u);
    for (;;) A->lcd_service();
}
/* ARM vector table installed in VBAR: aborts and undefined instructions go to
   ps1_fault on their own stack; IRQ, FIQ and SVC go on to the kernel's table */
static uint32_t fault_stack[1024] __attribute__((aligned(8)));
uint32_t ps1_fault_stack_top, ps1_vec_fwd[3];
__asm__(
"   .section .text.ps1_vectors,\"ax\",%progbits\n"
"   .arm\n .balign 32\n .global ps1_vectors\n"
"ps1_vectors:\n"
"   b .\n b 1f\n ldr pc, 9f\n b 2f\n b 3f\n b .\n ldr pc, 10f\n ldr pc, 11f\n"
"9:  .word 0\n10: .word 0\n11: .word 0\n"
"1:  mov r0, #3\n b 4f\n"
"2:  mov r0, #2\n mrc p15, 0, r1, c6, c0, 2\n mrc p15, 0, r2, c5, c0, 1\n b 5f\n"
"3:  mov r0, #1\n mrc p15, 0, r1, c6, c0, 0\n mrc p15, 0, r2, c5, c0, 0\n b 5f\n"
"4:  mov r1, #0\n mov r2, #0\n"
"5:  ldr sp, =ps1_fault_stack_top\n ldr sp, [sp]\n"
"   ldr r3, =fault_regs\n str r0, [r3]\n"
"   mrs r0, spsr\n tst r0, #0x20\n subne lr, lr, #2\n subeq lr, lr, #4\n cmp r0, r0\n"
"   str lr, [r3, #4]\n str r0, [r3, #8]\n str r1, [r3, #12]\n str r2, [r3, #16]\n"
"   ldr r0, [r3]\n cmp r0, #1\n ldreq r0, [r3, #4]\n subeq r0, r0, #4\n streq r0, [r3, #4]\n"
"   mrs r0, cpsr\n bic r1, r0, #0x1f\n orr r1, r1, #0x13\n msr cpsr_c, r1\n mov r1, sp\n mov r2, lr\n msr cpsr_c, r0\n"
"   str r1, [r3, #20]\n str r2, [r3, #24]\n"
"   blx ps1_fault\n b .\n"
"   .ltorg\n .thumb\n .text\n");
extern char ps1_vectors[];
static void fault_install(void) {
    uint32_t old;
    __asm__ volatile("mrc p15, 0, %0, c12, c0, 0" : "=r"(old));
    fault_regs[7] = old;
    uint32_t *fw = (uint32_t *)(ps1_vectors + 32);
    fw[0] = old + 0x08; fw[1] = old + 0x18; fw[2] = old + 0x1c;
    ps1_fault_stack_top = (uint32_t)(fault_stack + 1024);
    if (A->dcache_clean) A->dcache_clean();
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0\n dsb\n isb\n mcr p15, 0, %1, c12, c0, 0\n isb"
                     : : "r"(0), "r"((uint32_t)ps1_vectors) : "memory");
}

/* ---------- host file access for the glue ---------- */
void *ps1_host_open(const char *path) { return nano_fs_open(path); }
uint32_t ps1_host_size(void *f) { return (uint32_t)nano_fs_size(f); }
int ps1_host_pread(void *f, uint32_t offset, void *dest, uint32_t length) {
    uint8_t *d = dest;
    uint32_t done = 0;
    while (done < length) {
        uint32_t n = length - done > 0x40000u ? 0x40000u : length - done;
        int got = nano_fs_pread(f, offset + done, d + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    return (int)done;
}
void ps1_host_close(void *f) { nano_fs_close(f); }
uint32_t ps1_host_usec(void) { return A->usec(); }
void *ps1_host_vram(void) { return ps1gpu_vram(A); }
static const char *gpu_state = "unai";

/* ---------- screen (kernel landscape 432x240: fb[x * 240 + 239 - y]) ---------- */
static void wait_ready(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
}
static void present(void) { if (A->dcache_clean) A->dcache_clean(); A->lcd_present(); A->lcd_service(); }
#define OX 56   /* 320 wide picture centred on 432 */
/* RGB565 -> ARGB8888 (bits replicated) from two byte tables: [0..255] the low byte (g low bits, b,
   alpha), [256..511] the high byte (r, g high bits). 2 KB, stays in the D-cache. */
static uint32_t blit_lut[512];
static void blit_init(void) {
    for (unsigned v = 0; v < 256; ++v) {
        uint32_t b = v & 31u, gl = v >> 5, r = v >> 3, gh = v & 7u;
        blit_lut[v] = 0xff000000u | gl << 10 | b << 3 | b >> 2;
        blit_lut[256 + v] = r << 19 | (r >> 2) << 16 | gh << 13 | (gh >> 1) << 8;
    }
}
/* n (multiple of 4) pixels of one panel row, in memory order: o[i] = argb(s[-320 * i]) */
static void blit_run(uint32_t *o, const uint16_t *s, unsigned n, const uint32_t *lut) {
    const uint32_t *hi = lut + 256;
    for (uint32_t *e = o + n; o != e; o += 4, s -= 4 * 320) {
        uint32_t p0 = s[0], p1 = s[-320], p2 = s[-640], p3 = s[-960];
        uint32_t l0 = lut[p0 & 255u], l1 = lut[p1 & 255u], h0 = hi[p0 >> 8], h1 = hi[p1 >> 8];
        uint32_t l2 = lut[p2 & 255u], l3 = lut[p3 & 255u], h2 = hi[p2 >> 8], h3 = hi[p3 >> 8];
        o[0] = l0 | h0; o[1] = l1 | h1; o[2] = l2 | h2; o[3] = l3 | h3;
    }
}
/* The panel buffer is uncached (Normal non-cacheable): the old blit stored single words 960 bytes
   apart (5.2 ms a picture on the device). Now every store run is contiguous (one panel row = one
   picture column, 48 pixels = 192 bytes at a time) so the store buffer can merge it into bursts.
   Blocks of 16 columns x 48 rows: the 48 source lines (32 bytes each) of a block stay in the
   D-cache for its 16 columns. Output is byte-identical to the old blit (host test, all 65536
   colours). */
static void blit(uint32_t *fb, const uint16_t *src) {
    if (!blit_lut[0]) blit_init();
    for (unsigned x0 = 0; x0 < 320; x0 += 16)
        for (unsigned y0 = 0; y0 < 240; y0 += 48)
            for (unsigned x = x0; x < x0 + 16; ++x)
                blit_run(fb + (OX + x) * 240 + 192 - y0, src + (y0 + 47) * 320 + x, 48, blit_lut);
}
static void put(uint32_t *fb, int x, int y, uint32_t c) { if ((unsigned)x < 432u && (unsigned)y < 240u) fb[x * 240 + 239 - y] = c; }
static void ring(uint32_t *fb, int cx, int cy, int r, uint32_t c) {
    for (int a = -r; a <= r; ++a) {
        int b = 0; while ((b + 1) * (b + 1) + a * a <= r * r) ++b;
        put(fb, cx + a, cy + b, c); put(fb, cx + a, cy - b, c); put(fb, cx + b, cy + a, c); put(fb, cx - b, cy + a, c);
    }
}
static void box(uint32_t *fb, int x0, int y0, int x1, int y1, uint32_t c) {
    for (int x = x0; x <= x1; ++x) { put(fb, x, y0, c); put(fb, x, y1, c); }
    for (int y = y0; y <= y1; ++y) { put(fb, x0, y, c); put(fb, x1, y, c); }
}

/* ---------- controls: the Arcade app's PlayStation layout (gk.land) and the portrait one ---------- */
static unsigned held;
/* the pixel under a control, from the game picture in cached RAM (black outside it) */
static const uint16_t *pad_src;
static uint32_t pad_base(int x, int y) {
    if ((unsigned)(x - OX) >= 320u) return 0xff000000u;
    uint32_t p = pad_src[y * 320 + (x - OX)], r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
    return 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
}
static void draw_controls(uint32_t *fb) {
    pad_src = ps1_core_pixels();
    ap_pic_x0 = OX; ap_pic_x1 = OX + 320;   /* pad_base is black outside the picture */
    gk_controls(fb, held, pad_base);   /* portrait: over black, base unused */
}
static void pads_init(void) {
    ap_layout_ps1(&gk.land, PS_UP, PS_DOWN, PS_LEFT, PS_RIGHT, PS_TRIANGLE, PS_CIRCLE, PS_CROSS, PS_SQUARE,
                  PS_L1, PS_R1, PS_L2, PS_R2, PS_SELECT, PS_START);
    ap_layout_ps1_portrait(&gk.port, PS_UP, PS_DOWN, PS_LEFT, PS_RIGHT, PS_TRIANGLE, PS_CIRCLE, PS_CROSS, PS_SQUARE,
                           PS_L1, PS_R1, PS_L2, PS_R2, PS_SELECT, PS_START);
    gk_set_portrait_picture(0, 180);
}
static int dualshock;   /* Arcade's Controller: DualShock (standalone: always Digital) */
static unsigned touch_keys(int *n_out, int *menu) {
    held = gk_touch(n_out, menu);
    if (dualshock) {   /* left stick: the touch D-pad at full deflection, else the analogue tilt */
        int x = held & PS_LEFT ? -32767 : held & PS_RIGHT ? 32767 : 0;
        int y = held & PS_UP ? -32767 : held & PS_DOWN ? 32767 : 0;
        if (!x && !y) x = gk_tilt_analog(32767);
        ps1_core_stick(x, y);
    }
    return held;
}

/* ---------- audio: stereo ring at 44100 ---------- */
#define RING 16384u
static int16_t ring_buf[RING * 2];
static uint32_t wpos, audio_ok, audio_resyncs;
static int16_t drain[2 * 2048];
/* game kit menu: silence the ring while paused, then write ahead of the player again */
static void audio_pause(int paused) {
    if (audio_ok != 1u) return;
    if (paused) memset(ring_buf, 0, sizeof ring_buf);
    else wpos = nano_app_audio_position() + 44100u / 15u;
    if (A->dcache_clean) A->dcache_clean();
}
static void audio_pump(void) {
    if (!audio_ok) {
        memset(ring_buf, 0, sizeof ring_buf);
        audio_ok = nano_app_audio_start(ring_buf, RING, 44100, 1) ? 1u : 2u;
        wpos = nano_app_audio_position() + 44100u / 15u;
    }
    unsigned got = ps1_core_audio(drain, 2048);
    if (audio_ok != 1u) return;
    uint32_t play = nano_app_audio_position();
    uint32_t ahead = (wpos - play) % RING;
    if (ahead < 44100u / 60u || ahead > RING / 2u) { wpos = play + 44100u / 15u; ++audio_resyncs; }
    for (unsigned i = 0; i < got; ++i) {
        uint32_t w = (wpos + i) % RING;
        ring_buf[w * 2] = drain[i * 2]; ring_buf[w * 2 + 1] = drain[i * 2 + 1];
    }
    wpos += got;
    nano_app_audio_service();
}

/* ---------- picker ---------- */
/* Games: the legacy chunked discs (Games/NN/disc.idx, named by library.txt), then every
   .cue in /Data/PS1 and in its subfolders (one level), named after the file. */
static const char *const legacy[] = { "/Data/PS1/Games/00", "/Data/PS1/Games/01", "/Data/PS1/Games/02", "/Data/PS1/Games/03", "/Data/PS1" };
#define NLEGACY (sizeof legacy / sizeof legacy[0])
#define MAXG 40
static char discs[MAXG][200];
static char names[MAXG][44];
static unsigned ngames;
static void library_names(void) {
    static char lib[512];
    nano_file_t *f = nano_fs_open("/Data/PS1/library.txt");
    if (!f) return;
    int n = nano_fs_pread(f, 0, lib, sizeof lib - 1);
    nano_fs_close(f);
    if (n <= 0) return;
    lib[n] = 0;
    unsigned line = 0, k = 0;
    for (int i = 0; i < n && line < NLEGACY - 1; ++i) {
        char ch = lib[i];
        if (ch == '\n' || ch == '\r') { if (k) { names[line][k] = 0; ++line; k = 0; } continue; }
        if (k + 1 < sizeof names[0] && ch >= 32 && ch < 127) names[line][k++] = ch;
    }
    if (k && line < NLEGACY - 1) names[line][k] = 0;
}
static bool is_cue(const char *n) {
    size_t k = strlen(n);
    return k > 4 && n[k - 4] == '.' && (n[k - 3] | 32) == 'c' && (n[k - 2] | 32) == 'u' && (n[k - 1] | 32) == 'e';
}
/* listing callbacks may not open files: collect names, then act */
struct scan { char folder[200]; char found[MAXG][100]; bool dir[MAXG]; unsigned n; };
static int scan_one(void *arg, const char *name, int is_dir) {
    struct scan *sc = (struct scan *)arg;
    if (sc->n >= MAXG || strlen(name) >= sizeof sc->found[0]) return 0;
    if (!is_dir && !is_cue(name)) return 0;
    if (is_dir && !strcmp(name, "Games")) return 0;
    for (unsigned i = 0; i < sc->n; ++i) if (!strcmp(sc->found[i], name)) return 0;   /* NanoEmu lists a folder once per file */
    memcpy(sc->found[sc->n], name, strlen(name) + 1); sc->dir[sc->n++] = is_dir != 0;
    return 0;
}
static void add_cue(const char *folder, const char *file) {
    size_t a = strlen(folder), b = strlen(file);
    if (ngames >= MAXG || a + 1 + b + 1 > sizeof discs[0]) return;
    memcpy(discs[ngames], folder, a); discs[ngames][a] = '/'; memcpy(discs[ngames] + a + 1, file, b + 1);
    /* menu name: the file name without ".cue" and without trailing "(Europe) (En,Fr)" tags */
    size_t k = b - 4;
    for (size_t i = 1; i < k; ++i) if (file[i] == '(' && file[i - 1] == ' ') { k = i - 1; break; }
    if (k > sizeof names[0] - 1) k = sizeof names[0] - 1;
    memcpy(names[ngames], file, k); names[ngames][k] = 0;
    ++ngames;
}
static void scan_cues(void) {
    static struct scan top, sub;
    memcpy(top.folder, "/Data/PS1", 10); top.n = 0;
    if (nano_fs_list(top.folder, scan_one, &top) != 0) return;
    for (unsigned i = 0; i < top.n; ++i) if (!top.dir[i]) add_cue(top.folder, top.found[i]);
    for (unsigned i = 0; i < top.n; ++i) {
        if (!top.dir[i]) continue;
        size_t a = strlen(top.folder), b = strlen(top.found[i]);
        if (a + 1 + b + 1 > sizeof sub.folder) continue;
        memcpy(sub.folder, top.folder, a); sub.folder[a] = '/'; memcpy(sub.folder + a + 1, top.found[i], b + 1);
        sub.n = 0;
        ui_message("PlayStation", "Finding games", top.found[i]);
        if (nano_fs_list(sub.folder, scan_one, &sub) != 0) continue;
        for (unsigned j = 0; j < sub.n; ++j) if (!sub.dir[j]) add_cue(sub.folder, sub.found[j]);
    }
}
static int pick(void) {
    if (gk_arcade()) {   /* Arcade chose the disc (a .cue, or a folder with disc.idx): no scan, no picker */
        const char *c = gk_arcade();
        size_t n = strlen(c);
        char p[220];
        nano_file_t *f = 0;
        if (n + 10 < sizeof p && n < sizeof discs[0]) {
            memcpy(p, c, n + 1);
            if (!is_cue(c)) memcpy(p + n, "/disc.idx", 10);
            f = nano_fs_open(p);
        }
        if (!f) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; }
        nano_fs_close(f);
        memcpy(discs[0], c, n + 1);
        const char *t = gk.L->title[0] ? gk.L->title : "PlayStation";
        size_t k = strlen(t); if (k > sizeof names[0] - 1) k = sizeof names[0] - 1;
        memcpy(names[0], t, k); names[0][k] = 0;
        ngames = 1;
        return 0;
    }
    library_names();
    for (unsigned i = 0; i < NLEGACY; ++i) {
        char p[64];
        unsigned n = (unsigned)strlen(legacy[i]);
        memcpy(p, legacy[i], n); memcpy(p + n, "/disc.idx", 10);
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        nano_fs_close(f);
        char name[44];
        if (names[i][0] && i != NLEGACY - 1) memcpy(name, names[i], sizeof name);
        else {
            const char *t = i == NLEGACY - 1 ? "Disc in /Data/PS1" : "Disc ";
            unsigned k = 0; while (t[k]) { name[k] = t[k]; ++k; }
            if (i != NLEGACY - 1) { name[k++] = (char)('0' + i / 10); name[k++] = (char)('0' + i % 10); }
            name[k] = 0;
        }
        memcpy(discs[ngames], legacy[i], n + 1);
        memcpy(names[ngames], name, sizeof name);
        ++ngames;
    }
    scan_cues();
    if (!ngames) return -1;
#ifdef NANO_EMU_FILES_ADDR
    return 0;   /* NanoEmu: no touch input, take the first disc */
#endif
    const char *list[MAXG];
    for (unsigned r = 0; r < ngames; ++r) list[r] = names[r];
    int r = ui_menu("PlayStation", list, 0, (int)ngames);
    return r < 0 ? -2 : r;
}

static void loading(const char *name) { ui_message("PlayStation", name, "Loading disc..."); }

/* ---------- device log: /Data/PS1/debug.log (only with Debug info on) ----------
   The core cannot create files, so this needs a prepared 32 KiB file there (zero-filled, made
   on the Mac in Disk Mode). It is written (the save envelope: read it with `strings`) when the
   game has made no new picture for 2 s, or only black ones for 5 s: at the start of each such
   stall and 10, 20, 30 s into it (60 writes a run at most), and once on Home. It holds the
   start-up lines, the onset of the latest stall and its latest state, each from ps1_core_diag. */
#define DLOG_PATH "/Data/PS1/debug.log"
#ifdef PS1_DLOG_ALWAYS   /* emulator tests: log without the Debug setting */
#define DLOG_ON 1
#else
#define DLOG_ON gk.debug
#endif
#define DLOG_BLOCK 3600u
static char dlog_head[640], dlog_first[DLOG_BLOCK], dlog_last[DLOG_BLOCK], dlog_out[640 + 2u * DLOG_BLOCK + 64u];
static int dlog_state;   /* 0 not opened, 1 open, -1 missing or failed */
static unsigned dlog_writes, dlog_seq;
static int dlog_open_rc = 99, dlog_store_rc = 99;   /* 99 = not tried; shown on the Debug exit page */
static void dlog_cat(char *d, unsigned cap, const char *s) { unsigned n = (unsigned)strlen(d); while (*s && n + 1 < cap) d[n++] = *s++; d[n] = 0; }
static void dlog_num(char *d, unsigned cap, uint32_t v) { char t[12]; int k = 0; do t[k++] = (char)('0' + v % 10u); while (v /= 10u); char o[12]; int j = 0; while (k) o[j++] = t[--k]; o[j] = 0; dlog_cat(d, cap, o); }
/* why: "stall" or "exit"; secs: play time; quiet: ms since the last new picture */
static void dlog_block(char *b, const char *why, uint32_t secs, uint32_t quiet, int black) {
    b[0] = 0;
    dlog_cat(b, DLOG_BLOCK, "== "); dlog_cat(b, DLOG_BLOCK, why); dlog_cat(b, DLOG_BLOCK, " at "); dlog_num(b, DLOG_BLOCK, secs);
    dlog_cat(b, DLOG_BLOCK, " s, no new picture for "); dlog_num(b, DLOG_BLOCK, quiet); dlog_cat(b, DLOG_BLOCK, black ? " ms, picture black\n" : " ms\n");
    unsigned n = (unsigned)strlen(b);
    ps1_core_diag(b + n, DLOG_BLOCK - n);
    uint32_t g[PS1GPU_STATS]; ps1gpu_stats(g);
    dlog_cat(b, DLOG_BLOCK, "renderer "); dlog_cat(b, DLOG_BLOCK, g[10] ? "fault->cpu" : gpu_state);
    dlog_cat(b, DLOG_BLOCK, " mbx frames "); dlog_num(b, DLOG_BLOCK, g[39]); dlog_cat(b, DLOG_BLOCK, " unai frames "); dlog_num(b, DLOG_BLOCK, g[66]);
    dlog_cat(b, DLOG_BLOCK, " prims "); dlog_num(b, DLOG_BLOCK, g[0]); dlog_cat(b, DLOG_BLOCK, " draws "); dlog_num(b, DLOG_BLOCK, g[1]); dlog_cat(b, DLOG_BLOCK, " scenes "); dlog_num(b, DLOG_BLOCK, g[2]);
    dlog_cat(b, DLOG_BLOCK, " cpu cmds "); dlog_num(b, DLOG_BLOCK, g[4]);
    dlog_cat(b, DLOG_BLOCK, " faults "); dlog_num(b, DLOG_BLOCK, g[10]); dlog_cat(b, DLOG_BLOCK, " retries "); dlog_num(b, DLOG_BLOCK, g[38]); dlog_cat(b, DLOG_BLOCK, "\n");
}
static void dlog_write(void) {
    if (dlog_state < 0 || dlog_writes >= 60u) return;
    if (!dlog_state) { dlog_open_rc = nano_fs_save_open(DLOG_PATH, 0x50533144u /* PS1D */, 1u); dlog_state = dlog_open_rc >= 0 ? 1 : -1; }
    if (dlog_state < 0) { text("\nDLOG missing " DLOG_PATH); publish(); return; }
    dlog_out[0] = 0;
    dlog_cat(dlog_out, sizeof dlog_out, "PS1LOG seq "); dlog_num(dlog_out, sizeof dlog_out, ++dlog_seq); dlog_cat(dlog_out, sizeof dlog_out, "\n");
    dlog_cat(dlog_out, sizeof dlog_out, dlog_head); dlog_cat(dlog_out, sizeof dlog_out, dlog_first);
    if (dlog_last[0]) dlog_cat(dlog_out, sizeof dlog_out, dlog_last);
    dlog_cat(dlog_out, sizeof dlog_out, "END\n");
    uint32_t t = A->usec();
    int rc = nano_fs_save_store(dlog_out, (uint32_t)strlen(dlog_out));
    dlog_store_rc = rc;
    ++dlog_writes;
    text("\nDLOG store rc/us "); word((uint32_t)rc); word(A->usec() - t); publish();
    if (rc) dlog_state = -1;   /* a failed store needs a fresh mount: stop */
}

/* ---------- main ---------- */
/* Memory card 1, a raw 128 KiB card (.mcr) for each game. A .cue's card is
 * /Data/PS1/<name>.mcr without "(Disc N)", so the discs of one game share it. */
static uint8_t *card_region(uint32_t loaded, uint32_t *size) {
    uint32_t st[8]; ps1_core_stats(st);
    *size = loaded || st[6] ? 0x20000u : 0;   /* st[6]: writes by the game */
    return (uint8_t *)ps1_core_card();
}
static void card_place(const uint8_t *d, uint32_t n) { if (n >= 0x20000u && d[0] == 'M' && d[1] == 'C') memcpy(ps1_core_card(), d, 0x20000u); }
static void card_open(const char *disc) {
    static char sp[NSV_PATH_MAX], sa[3][NSV_PATH_MAX];
    const char *alt[4] = {0};
    if (!is_cue(disc)) {
        size_t n = strlen(disc);
        if (n + 10 > sizeof sp) return;
        memcpy(sp, disc, n); strcpy(sp + n, "/card.mcr");
    } else {
        const char *name = strrchr(disc, '/'); name = name ? name + 1 : disc;
        size_t n = strlen(name) - 4, k = 10;
        memcpy(sp, "/Data/PS1/", 10);
        if (n + 15 > sizeof sp) return;
        for (size_t i = 0; i < n; ++i) {
            if (!strncmp(name + i, " (Disc ", 7) || !strncmp(name + i, " (disc ", 7)) {
                size_t e = i; while (e < n && name[e] != ')') ++e;
                if (e < n) { i = e; continue; }
            }
            sp[k++] = name[i];
        }
        strcpy(sp + k, ".mcr");
        static const char *const ext[3] = { ".mcr", ".srm", ".mcd" };
        for (int i = 0, m = 0; i < 3; ++i) if (gks_path(sa[i], disc, ext[i]) && strcmp(sa[i], sp)) alt[m++] = sa[i];
    }
    gks_add_placed(sp, alt, card_region, card_place);
}

int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_PS1);
    gk_init(api, "PlayStation", audio_pause);
    gk.on_debug = ps1_core_set_prof;
    (void)ap_cpu_mhz();   /* read CLKCON once here, before the game runs (as N64 does); the Debug HUD then uses the cached value */
    pads_init();
    fault_install();
#ifdef PS1_FAULT_TEST
    ps1_host_mark("fault test: line one"); ps1_host_mark("fault test: line two");
    ps1_host_mark("fault test: undefined instruction");
    __builtin_trap();
#endif
    text("NANOOS PS1 build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nPS1 FAIL init\n"); publish(); return 1; }
    {   /* on-screen start-up steps: the first frame used to be the game list */
        int fast = NGAME_API_TABLE(api) >= 25 && api->nand_volume_handoff && api->nand_volume_handoff();
        if (gk_status_screens()) ui_message("PlayStation", "Starting", fast ? "Opening disk..." : "Scanning the disk (up to 2 min)...");
    }
    int mrc = nano_fs_mount();
    static char mount_code[40];
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]);
      char *q = mount_code; const char *pre = "code "; while (*pre) *q++ = *pre++;
      hex8(q, (uint32_t)mrc); q += 8; *q++ = ' '; hex8(q, d[1]); q += 8; *q++ = ' '; hex8(q, d[2]); }
    publish();
    if (mrc) { text("\nPS1 FAIL mount\n"); publish(); ui_message("Could not open the disk", mount_code, "Press Home"); return 1; }
    if (gk_status_screens()) ui_message("PlayStation", "Starting", "Finding games...");

    int slot = pick();
    if (slot < 0) { text(slot == -1 ? "\nPS1 FAIL no discs found\n" : "\nPS1 quit at picker\n"); publish(); return 0; }
    text("\nDISC "); text(discs[slot]); text(" "); text(names[slot]);
    publish();
    if (gk_status_screens()) { loading(names[slot]); show_name = names[slot]; }
    ps1_host_mark("core: starting");

    uint32_t t0 = A->usec();
    dualshock = gk_arcade_opt(NGAME_OPT_CONTROLLER, 0) == 1;
    gk.tilt_stick = (uint8_t)dualshock;   /* Tilt: Analogue moves the stick, not the D-pad */
    ps1_core_set_dualshock(dualshock);
    const char *err = ps1_core_start(discs[slot]);
    uint32_t st[8]; ps1_core_stats(st);
    text("\nSTART us "); word(A->usec() - t0); text("disc bytes "); word(st[7]); text("windows/us/errors "); word(st[2]); word(st[3]); word(st[4]);
    { uint32_t u, f, l, b; nano_heap_stats(&u, &f, &l, &b); text("\nHEAP used/free/largest "); word(u); word(f); word(l); }
    if (err) { text("\nPS1 FAIL "); text(err); text("\n"); publish(); return 1; }
    card_open(discs[slot]);
    text(ps1_core_period() == 20000u ? "\nREGION PAL" : "\nREGION NTSC");
    publish();
#if defined(NANO_EMU_FILES_ADDR) || defined(PS1_STATE_AUTOLOAD)   /* emulator tests only: device builds never auto-load a save state (saves are out of v1) */
    { /* skip-intro: resume from <disc>/state.bin when present */
        /* legacy disc: <folder>/state.bin; .cue: <name>.state beside it */
        char sp[sizeof discs[0] + 12]; unsigned n = (unsigned)strlen(discs[slot]);
        memcpy(sp, discs[slot], n);
        if (is_cue(discs[slot])) memcpy(sp + n - 4, ".state", 7); else memcpy(sp + n, "/state.bin", 11);
        ps1_host_mark("state: loading");
        uint32_t ts = A->usec(); int sr = ps1_core_load_state(sp);
        ps1_host_mark(sr ? "state: failed, running first frame" : "state: loaded, running first frame");
        text("\nSTATE "); word((uint32_t)sr); word(A->usec() - ts); publish();
    }
#endif

    { /* renderer: /Data/PS1/renderer.txt = auto (default: per frame, the cheaper), gpu (MBX) or cpu (unai);
         /Data/PS1/gpu_off forces cpu. unai also when the MBX cannot open or faults. */
        char want[8] = {0};
        void *f = ps1_host_open("/Data/PS1/renderer.txt");
        if (f) { ps1_host_pread(f, 0, want, sizeof want - 1u); ps1_host_close(f); }
        for (unsigned i = 0; i < sizeof want; ++i) if (want[i] >= 'A' && want[i] <= 'Z') want[i] = (char)(want[i] + 32);
        int mode = !memcmp(want, "cpu", 3) ? -1 : !memcmp(want, "gpu", 3) ? PS1GPU_GPU : PS1GPU_AUTO;
        void *off = ps1_host_open("/Data/PS1/gpu_off");
        if (off) { ps1_host_close(off); mode = -1; }
#ifdef PS1_FORCE_UNAI   /* A/B build: unai only, the MBX is never opened */
        mode = -1;
#endif
#ifdef PS1_FORCE_GPU    /* A/B build: the MBX always, as renderer.txt = gpu (gpu_off still wins) */
        if (!off) mode = PS1GPU_GPU;
#endif
        int gr = mode < 0 ? 1 : ps1gpu_start(A, mode);
        gpu_state = mode < 0 ? (off ? "off" : "cpu") : gr ? "failed" : mode == PS1GPU_GPU ? "gpu" : "auto";
        text("\nGPU "); text(gpu_state); word((uint32_t)gr); publish();
    }
    dlog_cat(dlog_head, sizeof dlog_head, "build " __DATE__ " " __TIME__ "\ndisc "); dlog_cat(dlog_head, sizeof dlog_head, discs[slot]);
    dlog_cat(dlog_head, sizeof dlog_head, ps1_core_period() == 20000u ? " PAL gpu " : " NTSC gpu "); dlog_cat(dlog_head, sizeof dlog_head, gpu_state); dlog_cat(dlog_head, sizeof dlog_head, "\n");
    ps1_core_set_prof(gk.debug);
#ifdef PS1_PROF_REPORT
    ps1_core_set_prof(1);   /* measurement builds only */
#endif
    const uint32_t period = ps1_core_period();
    uint32_t copy_p_sum = 0, blits_p = 0, redraw = 0;
    uint32_t wait_sum = 0, copy_sum = 0, clear_sum = 0, pad_sum = 0, present_sum = 0;
    uint32_t frames = 0, emu_sum = 0, emu_max = 0, blit_sum = 0, late = 0, touches_max = 0, last_video = 0, blits = 0;
    uint32_t next = A->usec(), started = next, first_picture = 0;
    /* one snapshot a second for the last 16 s, so the speed page can show the race alone */
    uint32_t idle_sum = 0, r_last = started, rn = 0;
    static uint32_t r_t[16], r_b[16], r_f[16], r_i[16], r_e[16], r_p[16][6];
    static char dbg_line[4][64];   /* lines stay under ~44 chars; room to spare */ static bool dbg_fresh = 1;
    uint32_t paced_at = 0, ema_work = 0, unpaced = 0, io_sum = 0, snd_sum = 0, pin_sum = 0;
    uint32_t dl_video = 0, dl_seen = next, dl_black = 0, dl_wrote = 0; int dl_stalled = 0, dl_reported = 0;   /* device log */
    ui_meter_t meter = {0};
    for (;;) {
        uint32_t io0 = A->usec();
        nano_input_t in;
        nano_app_poll_input(&in);
        pin_sum += A->usec() - io0;
        if (in.home_pressed) break;
        int n = 0, menu = 0;
        unsigned keys = touch_keys(&n, &menu);
#ifdef PS1_EMU_DEBUG_AT   /* NanoEmu only: Debug info on at this frame, as the menu toggle does */
        if (frames == PS1_EMU_DEBUG_AT) { gk.fps = 1; gk.debug = 1; if (gk.on_debug) gk.on_debug(1); }
#endif
#ifdef PS1_AUTOPILOT   /* NanoEmu only (no touch there): tap Start, then Cross, every PS1_AUTOPILOT frames */
        if (frames > 600u) { uint32_t ph = frames % (2u * PS1_AUTOPILOT);
            if (ph < 8u) keys |= frames < PS1_AUTOPILOT_START_UNTIL ? PS_START : PS_CROSS;
            else if (ph - PS1_AUTOPILOT < 8u) keys |= PS_CROSS; }
#endif
        if ((uint32_t)n > touches_max) touches_max = (uint32_t)n;
#ifdef GK_TEST_MENU_FRAME   /* emulator check only: open the menu by itself */
        if (frames == GK_TEST_MENU_FRAME) menu = 1;
#endif
        if (menu) {
            uint32_t p0 = A->usec();
            if (gk_menu() == GK_EXIT) break;
            uint32_t away = A->usec() - p0;
            started += away; r_last = A->usec(); next = A->usec();   /* the pause is not play time */
            meter = (ui_meter_t){0}; redraw = 3; dl_seen = A->usec(); dl_black = 0;
            continue;
        }

        uint32_t a = A->usec(); io_sum += a - io0;
        ps1_core_frame(keys);
        ps1gpu_frame();
        gks_poll();
        if (frames >= 1) show_name = 0;   /* two frames done: stop drawing marks over the game */
        uint32_t b = A->usec();
        if (frames < 3) ps1_host_mark("loop: audio");
        audio_pump();
        if (frames < 3) ps1_host_mark("loop: audio done");

        uint32_t v[8]; ps1_core_stats(v);
        ui_meter(&meter, A->usec(), v[0], frames + 1, period == 20000u ? 5000u : 5994u);
        uint32_t c = A->usec(), d = c; snd_sum += c - b;   /* sound and the meter */
        if (frames < 2 || v[0] != last_video || redraw) {   /* only copy when the game produced a new picture */
            int full = frames < 2 || redraw;   /* first frames, or the menu was on screen */
            if (redraw) --redraw;
            last_video = v[0];
            uint32_t w0 = A->usec();
            wait_ready();
            if (frames < 3) ps1_host_mark("loop: lcd ready");
            c = A->usec(); wait_sum += c - w0;
            uint32_t *fb = A->lcd_back();
            if (full && (frames < 2 || !gk_portrait())) for (unsigned i = 0; i < 240u * 432u; ++i) fb[i] = 0xff000000u;
            uint32_t t1, t2;
            if (gk_portrait()) {   /* 240x180 at the top, controls on black below */
                gk_blit_p43(fb, ps1_core_pixels(), 320, 0, 180);
                t1 = A->usec(); copy_p_sum += t1 - c; ++blits_p;
                t2 = t1;
            } else {
                blit(fb, ps1_core_pixels());
                t1 = A->usec(); copy_sum += t1 - c;
                ap_clear_outside(fb, OX, 0, 320, 240);
                t2 = A->usec(); clear_sum += t2 - t1;
            }
            draw_controls(fb);
            gk_hud_frames(fb, frames + 1, blits + 1, period == 20000u ? 5000u : 5994u);   /* game: vblanks run; screen: new pictures presented */
            if (gk.debug && dbg_line[0][0]) {   /* Debug info: three lines over the picture's top-left (Wide) or under it (Tall), as N64 */
                int x0 = gk_portrait() ? 4 : OX + 2, y0 = gk_portrait() ? 184 : 2;
                for (int i = 0; i < 4; ++i) if (dbg_line[i][0]) gk_text(fb, &f_small, x0, y0 + 14 * i, dbg_line[i], 0xffff00u, 0);
            }
            uint32_t t3 = A->usec(); pad_sum += t3 - t2;
            present();
            present_sum += A->usec() - t3;
            if (frames < 3) ps1_host_mark("loop: presented");
            d = A->usec();
            ++blits;
        }

        uint32_t emu = b - a;
        emu_sum += emu; if (emu > emu_max) emu_max = emu;
        blit_sum += d - c;
        ++frames;
        if (!first_picture) { ps1_core_stats(st); if (st[1]) first_picture = frames; }
        next += period;
        /* pacing. work = wall time of one frame without the wait (an average over ~8 frames). When the
           average is over the frame period the game cannot run at full speed: do not wait at all.
           (Before: after a slow frame reset the schedule, cheap frames waited out their period while
           the game ran at half speed; Crash in-level idled 27% at 55% speed.) */
        uint32_t now0 = A->usec(), work = paced_at ? now0 - paced_at : period;
        if (work < 500000u) ema_work = ema_work ? ema_work - ema_work / 8u + work / 8u : work;
        int32_t slack = (int32_t)(next - now0);
        if (slack > 0 && ema_work + period / 32u < period) { uint32_t i0 = now0; while ((int32_t)(next - A->usec()) > 0) { A->lcd_service(); nano_app_audio_service(); } idle_sum += A->usec() - i0; }
        else if (slack > 0) { next = now0; A->lcd_service(); nano_app_audio_service(); ++unpaced; }
        else { ++late; if (slack < -(int32_t)(4 * period)) next = now0; }
        paced_at = A->usec();
        ps1_core_behind(slack < 0);
        if (DLOG_ON) {   /* device log: no new picture for 2 s, or only black ones for 5 s */
            uint32_t now = A->usec();
            if (v[0] != dl_video) { dl_video = v[0]; dl_seen = now;
                const uint16_t *px = ps1_core_pixels(); int lit = 0;
                for (unsigned i = 0; i < 320u * 240u; i += 61u) if (px[i]) { lit = 1; break; }
                if (lit || !dl_black) dl_black = lit ? 0u : now; }
            uint32_t quiet = now - dl_seen;
            int black = dl_black && now - dl_black > 5000000u;
            if (frames > 120u && (quiet > 2000000u || black)) {
                if (!dl_stalled || (dl_stalled < 4 && now - dl_wrote > 10000000u)) {
                    /* a new stall: its first moment goes to "onset", 10 / 20 / 30 s later to "latest" */
                    if (!dl_stalled) dlog_last[0] = 0;
                    dlog_block(dl_stalled ? dlog_last : dlog_first, "stall", (now - started) / 1000000u, quiet / 1000u, black);
                    /* a stall still there 10 s on goes to the report too (once: it is 8 KB) */
                    if (dl_stalled == 1 && !dl_reported) { dl_reported = 1; unsigned keep = used; text("\nSTALL onset\n"); text(dlog_first); text("STALL +10s\n"); text(dlog_last); publish(); if (used >= sizeof report - 2) used = keep; }
                    dlog_write();
                    dl_wrote = A->usec(); ++dl_stalled;
                    next = A->usec();   /* the write is not play time */
                }
            } else dl_stalled = 0;
        } else { dl_seen = A->usec(); dl_black = 0; dl_stalled = 0; }
        if (gk.debug) { uint32_t now = A->usec();
          if (now - r_last >= 1000000u) { unsigned k = rn & 15u, k1 = (rn - 1u) & 15u; r_last = now; r_t[k] = now; r_b[k] = blits; r_f[k] = frames; r_i[k] = idle_sum; r_e[k] = emu_sum; ps1_core_prof(r_p[k]);
            {   /* in-game Debug lines, from the last second: ms/frame emu, CPU, GPU draw, sound; renderer, MBX share, switches, dynarec flushes/s, idle */
                static uint32_t g0[2], fl0, io0_, sn0_, bl0_, pi0_, gp[PS1GPU_STATS]; uint32_t g[PS1GPU_STATS]; ps1gpu_stats(g);
                uint32_t df = rn && frames > r_f[k1] ? frames - r_f[k1] : 1u, dt = rn ? (now - r_t[k1]) / 1000u : 0u, *p1 = r_p[k], *p0 = r_p[k1];
                uint32_t e = rn ? (emu_sum - r_e[k1]) / df : 0u, gd = rn ? ((p1[1] - p0[1] > p1[0] - p0[0] ? p1[1] - p0[1] : p1[0] - p0[0])) / df : 0u,   /* draw runs inside the DMA chain: the larger, not the sum */ sn = rn ? (p1[2] - p0[2]) / df : 0u;
                uint32_t rest = rn ? (p1[3] - p0[3] + p1[4] - p0[4]) / df : 0u, cpu = e > gd + sn + rest ? e - gd - sn - rest : 0u;
                uint32_t hw = (g[39] - g0[0]) * 100u / df; if (hw > 100u) hw = 100u;
                char *q = dbg_line[0];
#define D(p, v) do { char t_[12]; int n_ = 0; uint32_t x_ = (v); do t_[n_++] = (char)('0' + x_ % 10u); while (x_ /= 10u); while (n_) *(p)++ = t_[--n_]; } while (0)
#define S(p, z) do { const char *z_ = (z); while (*z_) *(p)++ = *z_++; } while (0)
#define MS(p, us) do { uint32_t u_ = (us); if (u_ > 999999u) u_ = 999999u; D(p, u_ / 1000u); *(p)++ = '.'; D(p, u_ / 100u % 10u); } while (0)   /* at most "999.9" */
                bool soft = gpu_state[0] == 'u' || gpu_state[0] == 'c' || gpu_state[0] == 'o' || g[10];
                if (soft) hw = 0u;
                S(q, "emu "); MS(q, e); S(q, " cpu "); MS(q, cpu); S(q, " gpu "); MS(q, gd); *q = 0;
                q = dbg_line[1]; S(q, g[10] ? "fault" : gpu_state); S(q, ": mbx "); D(q, hw); S(q, "% sw "); D(q, g[40]); S(q, " fr "); MS(q, dt * 1000u / df);
                /* auto: probes so far, and what the last one measured, ms of render per vblank: m = MBX, u = unai (x: stopped early as hopeless) */
                if (g[43] == 1u && g[45] && q - dbg_line[1] < 36) { S(q, " p"); D(q, g[45]); S(q, " m"); MS(q, g[42]); S(q, " u"); MS(q, g[41]); if (g[73] & 1u) *q++ = 'x'; }
#ifdef PS1GPU_CLIENT_ASYNC
                if (hw) { S(q, (g[71] >> 31) ? " aq" : " ax"); D(q, ((g[71] & 0x7fffffffu) - (gp[71] & 0x7fffffffu)) / df); }   /* draws queued to the DMA FIFO feeder per frame; ax: queuing turned off */
#endif
                *q = 0;
                /* the rest of a frame: input+sound, screen copy+present (incl. waiting for the LCD), idle */
                if (hw) {   /* MBX: where its time goes, ms per frame: VRAM->texture (bg), texture blocks, draw calls, MBX wait, write-back to VRAM, commands; tiles/scene */
                    q = dbg_line[2];
#define GD(i) ((g[i] - gp[i]) / df)
                    S(q, "up"); MS(q, GD(8)); S(q, " tx"); MS(q, GD(9)); S(q, " sb"); MS(q, GD(14)); S(q, " wt"); MS(q, GD(6));
                    S(q, " wb"); MS(q, GD(7)); S(q, " c"); MS(q, GD(20)); S(q, " t"); D(q, g[2] - gp[2] ? (g[18] - gp[18]) / (g[2] - gp[2]) : 0u); S(q, " d"); D(q, GD(1));
                    S(q, g[54] - gp[54] ? " q" : " s"); if (g[55]) D(q, g[55]); *q = 0;   /* q: tiles queued, s: synchronous; then queue failures */
#undef GD
                } else {
                q = dbg_line[2]; S(q, "in "); MS(q, (pin_sum - pi0_) / df); *q++ = '+'; MS(q, (io_sum - io0_ - (pin_sum - pi0_)) / df); S(q, " snd "); MS(q, (snd_sum - sn0_) / df); S(q, " scr "); MS(q, (blit_sum + wait_sum - bl0_) / df);
                S(q, " idle "); D(q, dt ? (idle_sum - r_i[k1]) / 10u / dt : 0u); S(q, "% fl "); D(q, ps1_drc_flushes - fl0); *q = 0;
                }
                {   /* render time per frame on each renderer this second (what auto compares), and the MBX's parts the line above leaves out:
                       o = render time not in any part (should be ~0), fl = flushes from gpulib but tiles, cc = kept-background cache clean,
                       op = scene opens, fi = CPU fills */
#define GM(i) ((g[i] - gp[i]) / mf)
                    uint32_t mf = g[39] - gp[39], uf = g[66] - gp[66];
                    q = dbg_line[3]; *q = 0;
                    if (mf || uf) {
                        if (mf) { uint32_t R = GM(64), P = GM(20) + GM(67) + GM(14) + GM(6) + GM(7);
                            S(q, "mbx"); MS(q, R); S(q, " o"); MS(q, R > P ? R - P : 0u); S(q, " fl"); MS(q, GM(67)); S(q, " cc"); MS(q, GM(68)); S(q, " op"); MS(q, GM(69)); S(q, " fi"); MS(q, GM(58)); }
                        if (uf) { S(q, mf ? " u" : "unai"); MS(q, (g[65] - gp[65]) / uf); }
                        *q = 0;
                    }
#undef GM
                }
#undef D
#undef S
#undef MS
                if (!rn || dbg_fresh) dbg_line[0][0] = 0;   /* no full second since Debug went on */
                dbg_fresh = 0;
                memcpy(gp, g, sizeof gp); g0[0] = g[39]; fl0 = ps1_drc_flushes; io0_ = io_sum; pi0_ = pin_sum; sn0_ = snd_sum; bl0_ = blit_sum + wait_sum;
            }
            ++rn; } }
        else { dbg_line[0][0] = 0; dbg_fresh = 1; }
        if (frames == 60 || frames % 600 == 0) {
            unsigned keep = used;
            ps1_core_stats(st);
            text("\nRUN frames "); word(frames); text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max); text("ic/fl "); word(ps1_icache_flushes); word(ps1_drc_flushes); text("unpaced "); word(unpaced);
            text("blit_avg "); word(blit_sum / frames); text("late "); word(late); text("picture_at "); word(first_picture);
            text("pblit_avg/n "); word(blits_p ? copy_p_sum / blits_p : 0u); word(blits_p);
            text("video/disc_windows/disc_us/errors "); word(st[0]); word(st[2]); word(st[3]); word(st[4]);
            { uint32_t g[PS1GPU_STATS], pf[6], f = frames; ps1gpu_stats(g); ps1_core_prof(pf);
              text("\nGPU on/alias "); word((uint32_t)ps1gpu_active()); word(g[21]); text("prims/draws/scenes/tiles/bg/kept/fill "); word(g[0]); word(g[1]); word(g[2]); word(g[18]); word(g[3]); word(g[47]); word(g[48]); text("lastcpu "); word(g[49]); word(g[50]); word(g[51]); word(g[52]); word(g[53]); text("queued/qfail "); word(g[54]); word(g[55]);
              text("cpu_cmds all/area/mask/other "); word(g[4]); word(g[15]); word(g[16]); word(g[17]); text("blocks "); word(g[5]);
              text("faults/evict/hazard/full/err "); word(g[10]); word(g[11]); word(g[12]); word(g[19]); word(g[13]); word(g[22]); word(g[23]); word(g[24]); word(g[25]); text("retries "); word(g[38]); text("\nAUTO frames_mbx/switches/probes/cpu_us/mbx_us/home_mbx/clear_cpu/lost/last "); word(g[39]); word(g[40]); word(g[45]); word(g[41]); word(g[42]); word(g[46]); word(g[44]); word(g[72]); word(g[73]); text("\nMBXT "); for (unsigned i_ = 26; i_ < 38; ++i_) word(g[i_]);
              /* per-frame split, us: emu frame (all), of it: draw cmds (record + CPU draws), GPU submit, GPU wait, readback, bg upload, tex convert; then present */
              text("\nSPLIT us/frame emu "); word(emu_sum / f); text("cmds "); word(g[20] / f); text("submit "); word(g[14] / f); text("wait "); word(g[6] / f);
              text("readback "); word(g[7] / f); text("bg "); word(g[8] / f); text("convert "); word(g[9] / f); text("present "); word(blit_sum / f);
              text("\nPROF draw/dma/spu/cd/gpuw us "); word(pf[0]); word(pf[1]); word(pf[2]); word(pf[3]); word(pf[4]);
              text("\nMBXF mbx_frames/us unai_frames/us flush/cc/open/fill us async-off/queued "); word(g[39]); word(g[64]); word(g[66]); word(g[65]); word(g[67]); word(g[68]); word(g[69]); word(g[58]); word(g[70]); word(g[71]); }
#ifdef PS1GPU_AUTO_LOG
            { extern uint32_t ps1gpu_autolog[48], ps1gpu_autolog_n; text("\nALOG n "); word(ps1gpu_autolog_n); for (unsigned i_ = 0; i_ < 48; ++i_) word(ps1gpu_autolog[i_]); }
#endif
#ifdef PS1_CPU_REPORT
            { extern void ps1_core_cpu(uint32_t out[16]); uint32_t c[16]; ps1_core_cpu(c); text("\nCPU pc/epc/ra/sp/v0/a0/sr/cause code "); for (unsigned i_ = 0; i_ < 16; ++i_) word(c[i_]);
              extern void ps1_core_cpu_snap(uint32_t out[16]); ps1_core_cpu_snap(c); text("\nRIFAULT pc/epc/ra/sp ring "); for (unsigned i_ = 0; i_ < 16; ++i_) word(c[i_]); 
#ifdef PS1_JUMP_TRACE
              { extern void ps1_core_jumps(uint32_t out[64]); static uint32_t j_[64]; ps1_core_jumps(j_); text("\nJUMPS "); for (unsigned i_ = 0; i_ < 64; ++i_) word(j_[i_]); }
#ifdef PS1_BIOS_TRACE
              { extern void ps1_core_bios(uint32_t out[128]); static uint32_t b_[128]; ps1_core_bios(b_); text("\nBIOS "); for (unsigned i_ = 0; i_ < 128; ++i_) word(b_[i_]); }
#endif
#endif
              }
#endif
            publish();
            used = keep;
        }
    }
    uint32_t secs = (A->usec() - started) / 1000000u;
    if (DLOG_ON && dlog_state >= 0) {   /* device log: where the game was at Home */
        uint32_t now = A->usec();
        dlog_block(dlog_first[0] ? dlog_last : dlog_first, "exit", secs, (now - dl_seen) / 1000u, dl_black && now - dl_black > 5000000u);
        dlog_write();
    }
    nano_app_audio_stop();
    gks_flush();
    ps1gpu_stop();
    if (gk.debug) {   /* speed page on exit, so a photo carries the numbers (RAM reports do not survive disk mode) */
        static char sl[15][52]; const char *sv[15]; uint32_t pf[6]; ps1_core_prof(pf);
        extern uint32_t ps1_drc_flushes;
        uint32_t f = frames ? frames : 1u, tot = (A->usec() - started) / 1000u;
        uint32_t fps10 = tot ? (uint32_t)((uint64_t)blits * 10000u / tot) : 0, emu10 = tot ? (uint32_t)((uint64_t)frames * 10000u / tot) : 0;
#define D(p, v) do { char t_[12]; int n_ = 0; uint32_t x_ = (v); do t_[n_++] = (char)('0' + x_ % 10u); while (x_ /= 10u); while (n_) *(p)++ = t_[--n_]; } while (0)
#define S(p, z) do { const char *z_ = (z); while (*z_) *(p)++ = *z_++; } while (0)
#define MS(p, us) do { D(p, (us) / 1000u); *(p)++ = '.'; D(p, (us) / 100u % 10u); } while (0)
        char *q;
        q = sl[0]; S(q, "shown fps "); D(q, fps10 / 10u); *q++ = '.'; D(q, fps10 % 10u); S(q, "  emu fps "); D(q, emu10 / 10u); *q++ = '.'; D(q, emu10 % 10u); *q = 0;
        q = sl[1]; S(q, "ms/frame  emu "); MS(q, emu_sum / f); S(q, "  max "); MS(q, emu_max); *q = 0;
        q = sl[2]; S(q, " gpu draw "); MS(q, pf[0] / f); S(q, "  chain "); MS(q, pf[1] / f); *q = 0;
        q = sl[3]; S(q, " sound "); MS(q, pf[2] / f); S(q, "  cd "); MS(q, pf[3] / f); S(q, "  gpuw "); MS(q, pf[4] / f); *q = 0;
        q = sl[4]; S(q, " cpu+rest "); { uint32_t g = (pf[0] + pf[1] + pf[2] + pf[3] + pf[4]) / f, e = emu_sum / f; MS(q, e > g ? e - g : 0u); } *q = 0;
        { uint32_t bl = blits ? blits : 1u, bp = blits_p ? blits_p : 1u, bw = blits > blits_p ? blits - blits_p : 1u;
          q = sl[5]; S(q, " screen "); MS(q, blit_sum / bl); S(q, " pixels L "); MS(q, copy_sum / bw); S(q, " P "); MS(q, copy_p_sum / bp);
          S(q, " wait "); MS(q, wait_sum / bl); S(q, " late "); D(q, late); *q = 0; }
        { uint32_t bl = blits ? blits : 1u;
          q = sl[6]; S(q, " clear "); MS(q, clear_sum / bl); S(q, " pad "); MS(q, pad_sum / bl); S(q, " present "); MS(q, present_sum / bl);
          S(q, " flush "); D(q, ps1_drc_flushes); *q = 0; }
        q = sl[7]; S(q, "secs "); D(q, secs); S(q, "  idle "); D(q, tot ? (uint32_t)((uint64_t)idle_sum / 10u / tot) : 0u); S(q, "%");
        /* device log: open rc (0 or 1 = file ok, 99 = never tried, <0 = failed), store rc, writes */
        S(q, "  log o"); { int o_ = dlog_open_rc; if (o_ < 0) { *q++ = '-'; o_ = -o_; } D(q, (uint32_t)o_); } S(q, " s"); { int o_ = dlog_store_rc; if (o_ < 0) { *q++ = '-'; o_ = -o_; } D(q, (uint32_t)o_); } S(q, " w"); D(q, dlog_writes); *q = 0;
        {   /* the last 15 seconds before Menu: the race, without menus and loading */
            uint32_t now = A->usec(), k = rn > 15u ? (rn - 15u) & 15u : 0u;
            uint32_t t0 = rn ? r_t[k] : started, b0 = rn ? r_b[k] : 0u, f0 = rn ? r_f[k] : 0u, i0 = rn ? r_i[k] : 0u, e0 = rn ? r_e[k] : 0u;
            uint32_t dms = (now - t0) / 1000u, df = frames - f0 ? frames - f0 : 1u;
            q = sl[8]; S(q, "last "); D(q, dms / 1000u); S(q, "s shown ");
            { uint32_t x = dms ? (uint32_t)((uint64_t)(blits - b0) * 10000u / dms) : 0u; D(q, x / 10u); *q++ = '.'; D(q, x % 10u); }
            S(q, " emu "); { uint32_t x = dms ? (uint32_t)((uint64_t)(frames - f0) * 10000u / dms) : 0u; D(q, x / 10u); *q++ = '.'; D(q, x % 10u); }
            S(q, " "); MS(q, (emu_sum - e0) / df); S(q, "ms idle "); D(q, dms ? (uint32_t)((uint64_t)(idle_sum - i0) / 10u / dms) : 0u); S(q, "%"); *q = 0;
        }
        {   /* the same 15 s split: graphics draw, command chain, sound, cd, gpu wait, and the CPU rest */
            uint32_t k = rn > 15u ? (rn - 15u) & 15u : 0u, df = frames - (rn ? r_f[k] : 0u), z[6] = {0};
            if (!df) df = 1u;
            for (int i = 0; i < 6; ++i) z[i] = (pf[i] - (rn ? r_p[k][i] : 0u)) / df;
            uint32_t e = (emu_sum - (rn ? r_e[k] : 0u)) / df, g = z[0] + z[1] + z[2] + z[3] + z[4];
            q = sl[9]; S(q, "race draw "); MS(q, z[0]); S(q, " chain "); MS(q, z[1]); S(q, " snd "); MS(q, z[2]);
            S(q, " gw "); MS(q, z[4]); S(q, " cpu "); MS(q, e > g ? e - g : 0u); *q = 0;
        }
        {   /* GPU (MBX) split, ms/frame over the run: emu CPU = emu frame minus the graphics parts */
            uint32_t g[PS1GPU_STATS]; ps1gpu_stats(g);
            uint32_t gfx = (g[20] + g[14] + g[6] + g[7] + g[8] + g[9]) / f, e = emu_sum / f;
            /* renderer: mode, share of frames on the MBX, auto switches, last probe unai/MBX ms, faults, retries */
            q = sl[10]; S(q, "gpu "); S(q, g[10] ? "->cpu" : gpu_state); S(q, " "); D(q, (uint32_t)((uint64_t)g[39] * 100u / f)); S(q, "% sw "); D(q, g[40]);
            S(q, " c/g "); MS(q, g[41]); S(q, "/"); MS(q, g[42]); S(q, " f "); D(q, g[10]); S(q, " r "); D(q, g[38]);
            S(q, " p "); D(q, g[45]); *q++ = '/'; D(q, g[72]); *q = 0;   /* probes / of them stopped early */
            q = sl[11]; S(q, "ms cpu "); MS(q, e > gfx ? e - gfx : 0u); S(q, " cmd "); MS(q, g[20] / f); S(q, " sub "); MS(q, g[14] / f);
            S(q, " wait "); MS(q, (g[6] + g[7]) / f); S(q, " up "); MS(q, (g[8] + g[9]) / f); S(q, " pres "); MS(q, blit_sum / f); *q = 0;
        }
        {   /* per frame on each renderer (the lines above are per frame of the whole run): render time, its MBX parts, the rest (o) */
            uint32_t g[PS1GPU_STATS]; ps1gpu_stats(g);
            uint32_t mf = g[39] ? g[39] : 1u, uf = g[66] ? g[66] : 1u, R = g[64] / mf, P = (g[20] + g[67] + g[14] + g[6] + g[7]) / mf;
            q = sl[12]; S(q, "per frame mbx "); MS(q, g[64] / mf); S(q, " unai "); MS(q, g[65] / uf); S(q, " o "); MS(q, R > P ? R - P : 0u); *q = 0;
            q = sl[13]; S(q, " c "); MS(q, g[20] / mf); S(q, " s "); MS(q, g[14] / mf); S(q, " w "); MS(q, g[6] / mf); S(q, " b "); MS(q, g[7] / mf);
            S(q, " up "); MS(q, (g[8] + g[9]) / mf); S(q, " fl "); MS(q, g[67] / mf); *q = 0;
            q = sl[14]; S(q, " cc "); MS(q, g[68] / mf); S(q, " op "); MS(q, g[69] / mf); S(q, " fi "); MS(q, g[58] / mf);
            S(q, " t/s "); D(q, g[2] ? g[18] * 10u / g[2] : 0u); S(q, " sc/f "); D(q, g[2] * 10u / mf); *q = 0;
        }
#undef D
#undef S
#undef MS
        for (int i = 0; i < 15; ++i) sv[i] = sl[i];
        ui_lines("PlayStation speed", sv, 15, 0x0a60ffu);
        nano_input_t in; uint32_t t0 = A->usec();
        do { nano_app_poll_input(&in); A->lcd_service(); } while (in.home_pressed && A->usec() - t0 < 5000000u);
        t0 = A->usec();
        do { nano_app_poll_input(&in); A->lcd_service(); } while (!in.home_pressed && A->usec() - t0 < 120000000u);
    }
    ps1_core_stats(st);
    text("\nRUN frames "); word(frames); text("secs "); word(secs);
    if (frames) { text("emu_avg "); word(emu_sum / frames); text("max "); word(emu_max); text("blit_avg "); word(blit_sum / frames); }
    text("late "); word(late); text("blits "); word(blits); text("touch_max "); word(touches_max); text("picture_at "); word(first_picture);
    { uint32_t pf[6]; ps1_core_prof(pf); text("\nPROF us/frame draw/chain/spu/cd/gpuwrite "); for (int i = 0; i < 5; ++i) word(frames ? pf[i] / frames : 0); }
    { extern uint32_t ps1_drc_bytes, ps1_drc_flushes; text("\nDRC bytes "); word(ps1_drc_bytes); text("flushes "); word(ps1_drc_flushes); text("icache "); word(ps1_icache_flushes); }
    text("\nCORE video/picture/disc_windows/disc_us/errors/audio_drops/card "); for (int i = 0; i < 7; ++i) word(st[i]);
    text("\nAUDIO ok/resyncs "); word(audio_ok); word(audio_resyncs);
    text(frames >= 60 && first_picture && !st[4] ? "\nPS1 PASS\n" : "\nPS1 FAIL run\n");
    publish();
    return 0;
}
