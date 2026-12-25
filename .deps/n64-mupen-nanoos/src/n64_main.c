/* Nintendo 64 (Mupen64Plus: ARM dynarec CPU, HLE graphics on the MBX via gles2n64, or cxd4 RSP + rokuyon software RDP) on NanoOS: a game
 * picker for /Data/N64/*.z64, then the game scaled to 320x240 in the middle of the
 * landscape screen with touch controls (analog stick, D-pad, A, B, Z, L, R, C, Start)
 * and an FPS readout. Home quits back to NanoOS. No sound.
 * A report goes to the RAM mirrors (exported by the next NanoOS launch). */
#include "nano_app.h"
#ifndef N64_HOME_POLL
#define N64_HOME_POLL 0
#endif
#include "nano_fs.h"
#include "nano_heap.h"
#include "report.h"
#include "stdlib.h"
#include "string.h"
#include <stdbool.h>
#include "nano_ui.h"
#include "gamekit.h"   /* nano-gamekit: controls, portrait, pause menu */
#include "saves.h"
#include "../engine/mupen/port.h"

static const struct nanoos_api *A;

/* 256 KB stack: the core is not deep, but the menus and report keep big locals */
__asm__(".global __app_stack_size\n.set __app_stack_size, 0x40000");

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
static void hex8(char *p, uint32_t v) { for (int s = 28; s >= 0; s -= 4) *p++ = "0123456789abcdef"[(v >> s) & 15u]; *p = 0; }
static char *dec(char *p, uint32_t v) { char t[12]; int n = 0; do t[n++] = (char)('0' + v % 10u); while (v /= 10u); while (n) *p++ = t[--n]; *p = 0; return p; }
static char *str(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static int soft_file;   /* /Data/N64/SOFTRDP chose the software RDP */
#if N64_GL
void gl2_egl_stats(uint32_t *frames, uint32_t *software, uint32_t *fault);
uint32_t gl2_egl_recoveries(void);
extern int gl2_egl_last_rc, gl2_egl_last_site;
extern unsigned nano_gl_cmb[10], nano_tex_memo_skips, nano_tmem_gen;
#endif
static char *tenths(char *p, uint32_t x10) { p = dec(p, x10 / 10u); *p++ = '.'; *p++ = (char)('0' + x10 % 10u); *p = 0; return p; }

/* ---------- crash screen (from the PS1 app): CPU faults show where they happened ---------- */
static uint32_t fault_regs[8];
static const char *game_name = "";
void n64_fault(void) {
    static char l1[72], l2[72], l3[72];
    static const char *const kinds[4] = { "?", "data abort", "prefetch abort", "undefined instr" };
    uint32_t *r = fault_regs;
    char *p = str(l1, "CRASH "); p = str(p, kinds[r[0] & 3u]); p = str(p, " pc "); hex8(p, r[1]); p += 8; p = str(p, " lr "); hex8(p, r[6]);
    p = str(l2, "addr "); hex8(p, r[3]); p += 8; p = str(p, " fsr "); hex8(p, r[4]);
    p = str(l3, "N64 pc "); hex8(p, n64_pc()); p += 8; p = str(p, " VI "); dec(p, n64_frames);
    text("\n"); text(l1); text("\n"); text(l2); text("\n"); text(l3); publish();
    const char *v[4] = { game_name, l3, l2, l1 };
    ui_lines("Nintendo 64 crashed", v, 4, 0xd01010u);
    for (;;) A->lcd_service();
}
static uint32_t fault_stack[1024] __attribute__((aligned(8)));
uint32_t n64_fault_stack_top;
__asm__(
"   .section .text.n64_vectors,\"ax\",%progbits\n"
"   .arm\n .balign 32\n .global n64_vectors\n"
"n64_vectors:\n"
"   b .\n b 1f\n ldr pc, 9f\n b 2f\n b 3f\n b .\n ldr pc, 10f\n ldr pc, 11f\n"
"9:  .word 0\n10: .word 0\n11: .word 0\n"
"1:  mov r0, #3\n b 4f\n"
"2:  mov r0, #2\n mrc p15, 0, r1, c6, c0, 2\n mrc p15, 0, r2, c5, c0, 1\n b 5f\n"
"3:  mov r0, #1\n mrc p15, 0, r1, c6, c0, 0\n mrc p15, 0, r2, c5, c0, 0\n b 5f\n"
"4:  mov r1, #0\n mov r2, #0\n"
"5:  ldr sp, =n64_fault_stack_top\n ldr sp, [sp]\n"
"   ldr r3, =fault_regs\n str r0, [r3]\n"
"   mrs r0, spsr\n tst r0, #0x20\n subne lr, lr, #2\n subeq lr, lr, #4\n cmp r0, r0\n"
"   str lr, [r3, #4]\n str r0, [r3, #8]\n str r1, [r3, #12]\n str r2, [r3, #16]\n"
"   ldr r0, [r3]\n cmp r0, #1\n ldreq r0, [r3, #4]\n subeq r0, r0, #4\n streq r0, [r3, #4]\n"
"   mrs r0, cpsr\n bic r1, r0, #0x1f\n orr r1, r1, #0x13\n msr cpsr_c, r1\n mov r1, sp\n mov r2, lr\n msr cpsr_c, r0\n"
"   str r1, [r3, #20]\n str r2, [r3, #24]\n"
"   blx n64_fault\n b .\n"
"   .ltorg\n .thumb\n .text\n");
extern char n64_vectors[];
static void fault_install(void) {
    uint32_t old;
    __asm__ volatile("mrc p15, 0, %0, c12, c0, 0" : "=r"(old));
    fault_regs[7] = old;
    uint32_t *fw = (uint32_t *)(n64_vectors + 32);
    fw[0] = old + 0x08; fw[1] = old + 0x18; fw[2] = old + 0x1c;
    n64_fault_stack_top = (uint32_t)(fault_stack + 1024);
    if (A->dcache_clean) A->dcache_clean();
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0\n dsb\n isb\n mcr p15, 0, %1, c12, c0, 0\n isb"
                     : : "r"(0), "r"((uint32_t)n64_vectors) : "memory");
}

/* ---------- cartridge file, read on demand by the core ---------- */
static nano_file_t *cart;
static uint32_t cart_bytes, cart_swap, read_us, read_bytes;   /* swap: 0 z64, 1 v64 (16-bit), 2 n64 (32-bit) */
void *n64_alloc(unsigned size) { return malloc(size); }
void n64_free(void *p) { free(p); }
unsigned n64_cart_size(void) { return cart_bytes; }
bool n64_read_at(unsigned offset, void *dest, unsigned bytes) {
    uint8_t *d = dest;
    uint32_t done = 0, t0 = A->usec();
    while (done < bytes) {
        uint32_t n = bytes - done > 0x40000u ? 0x40000u : bytes - done;
        int got = nano_fs_pread(cart, offset + done, d + done, n);
        if (got <= 0) break;
        done += (uint32_t)got;
    }
    read_us += A->usec() - t0; read_bytes += done;
    if (cart_swap == 1) for (uint32_t i = 0; i + 1 < done; i += 2) { uint8_t t = d[i]; d[i] = d[i + 1]; d[i + 1] = t; }
    else if (cart_swap == 2) for (uint32_t i = 0; i + 3 < done; i += 4) { uint32_t w; memcpy(&w, d + i, 4); w = __builtin_bswap32(w); memcpy(d + i, &w, 4); }
    return done == bytes;
}

/* ---------- screen (kernel landscape 432x240: fb[x * 240 + 239 - y]) ---------- */
static void wait_ready(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
}
static void present(void) { if (A->dcache_clean) A->dcache_clean(); A->lcd_present(); A->lcd_service(); }
#define OX 56   /* 320 wide picture centred on 432 */
static inline uint32_t rgb(uint32_t p) {
    uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
    return 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
}
/* strips of 16 columns: each source row piece is one 32-byte cache line, read once,
   and the 16 output columns are each written in memory order (PS1 app) */
static void blit(uint32_t *fb, const uint16_t *src) {
    for (unsigned x0 = 0; x0 < 320; x0 += 16) {
        uint32_t *o = fb + (OX + x0) * 240 + 239;
        const uint32_t *s = (const uint32_t *)(src + x0);
        for (unsigned y = 0; y < 240; ++y, s += 160, --o) {
            for (unsigned k = 0; k < 8; ++k) {
                uint32_t w = s[k];
                o[(2 * k) * 240] = rgb(w & 0xffffu);
                o[(2 * k + 1) * 240] = rgb(w >> 16);
            }
        }
    }
}

#ifndef N64_PIC_COLS
#define N64_PIC_COLS 0
#endif
#if N64_PIC_COLS
/* the picture in the panel's column order (n64_picture_cm, see port.h): one straight run */
#ifndef N64_BURST_BLIT
#define N64_BURST_BLIT 1
#endif
#if N64_BURST_BLIT && defined(__arm__)
/* The LCD back buffer is Strongly-ordered memory (kernel memory map): every single-word
 * store is its own bus write that the core waits for. Store 4 words per STM instead. */
static inline void st4(uint32_t **o, const uint32_t *t) {
    __asm__ volatile("ldmia %1, {r0-r3}\n\tstmia %0!, {r0-r3}" : "+r"(*o) : "r"(t) : "r0", "r1", "r2", "r3", "memory");
}
static void blit_cm(uint32_t *fb, const uint16_t *src) {
    uint32_t *o = fb + OX * 240, t[8];
    const uint32_t *s = (const uint32_t *)src;
    for (unsigned i = 0; i < 320u * 240u / 2u; i += 4u, s += 4) {
        for (unsigned k = 0; k < 4u; ++k) { uint32_t w = s[k]; t[2 * k] = rgb(w & 0xffffu); t[2 * k + 1] = rgb(w >> 16); }
        st4(&o, t); st4(&o, t + 4);
    }
}
/* ap_clear_outside for the full-height landscape picture: the columns left and right of it */
static void clear_sides(uint32_t *fb) {
    static const uint32_t k[4] = { 0xff000000u, 0xff000000u, 0xff000000u, 0xff000000u };
    uint32_t *o = fb;
    for (unsigned i = 0; i < OX * 240u; i += 4u) st4(&o, k);
    o = fb + (OX + 320) * 240;
    for (unsigned i = (OX + 320) * 240u; i < 432u * 240u; i += 4u) st4(&o, k);
}
#define CLEAR_SIDES(fb) clear_sides(fb)
#else
static void blit_cm(uint32_t *fb, const uint16_t *src) {
    uint32_t *o = fb + OX * 240;
    const uint32_t *s = (const uint32_t *)src;
    for (unsigned i = 0; i < 320u * 240u / 2u; ++i, o += 2) { uint32_t w = s[i]; o[0] = rgb(w & 0xffffu); o[1] = rgb(w >> 16); }
}
#define CLEAR_SIDES(fb) ap_clear_outside(fb, OX, 0, 320, 240)
#endif
#if N64_PIC_COLS
/* N64_DIRECT_OUT (port.h): the GPU copy also stores the landscape picture into this buffer */
static uint32_t *out_fb(void) { if (gk_portrait()) return 0; wait_ready(); return A->lcd_back(); }
#endif
/* portrait, only for the frame after turning the iPod: gk_blit_p43 reading the column order */
static void blit_p43_cm(uint32_t *fb, const uint16_t *src) {
    uint32_t *o = fb;
    for (unsigned py = 0; py < 180; ++py) {
        const uint16_t *s = src + 239 - (py * 4u + 1u) / 3u;
        for (unsigned k = 0; k < 80; ++k, o += 3) {
            uint32_t p0 = s[(4 * k) * 240], p1 = s[(4 * k + 1) * 240], p2 = s[(4 * k + 2) * 240], p3 = s[(4 * k + 3) * 240];
            uint32_t m = GK_AVG565(p1, p2);
            o[0] = GK_565(p0); o[1] = GK_565(m); o[2] = GK_565(p3);
        }
    }
}
#endif

/* ---------- controls ---------- */
enum { K_A = 0x8000, K_B = 0x4000, K_Z = 0x2000, K_START = 0x1000, K_DU = 0x0800, K_DD = 0x0400,
       K_DL = 0x0200, K_DR = 0x0100, K_L = 0x0020, K_R = 0x0010, K_CU = 0x0008, K_CD = 0x0004,
       K_CL = 0x0002, K_CR = 0x0001 };
/* landscape: stick, C buttons; portrait (picture 240x180 on top): the same parts below it */
#define SR 46
#define SFULL 38  /* finger distance for a full tilt */
static int SX = 62, SY = 186, CX = 396, CY = 104;   /* stick and C-button centres, current orientation */
static unsigned held;
static int stick_x, stick_y, stick_on;
static void place(void) {
    if (gk_portrait()) { SX = 70; SY = 352; CX = 190; CY = 285; }
    else { SX = 62; SY = 186; CX = 396; CY = 104; }
}
static void layout(void) {
    ap_layout *L = &gk.land;
    memset(L, 0, sizeof *L);
    L->pad_x = 28; L->pad_y = 124; L->pad_r = 22;   /* small D-pad above the stick */
    L->up = K_DU; L->down = K_DD; L->left = K_DL; L->right = K_DR;
    ap_add(L, K_L, 22, 18, 18, 11, "L", AP_ROUND, 8);
    ap_add(L, K_Z, 22, 46, 18, 11, "Z", AP_ROUND, 8);
    ap_add(L, K_R, AP_W - 22, 18, 18, 11, "R", AP_ROUND, 8);
    ap_add(L, K_START, AP_W / 2, AP_SYS_Y, 24, AP_SYS_RY, "START", AP_SYSTEM, 0);
    ap_add(L, K_A, 398, 200, 26, 26, "A", AP_ROUND, 24);
    ap_add(L, K_B, 344, 184, 21, 21, "B", AP_ROUND, 20);
    ap_add(L, K_CU, 396, 104 - 22, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CD, 396, 104 + 22, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CL, 396 - 22, 104, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CR, 396 + 22, 104, 11, 11, 0, AP_ROUND, 10);
    ap_landscape_extras(L);
    L->menu_x = AP_W / 2 + 64; L->menu_y = AP_SYS_Y;   /* the right edge has the C buttons: menu next to START */
    L->hud_y = 62;   /* FPS stats box between Z and the D-pad */

    L = &gk.port;
    memset(L, 0, sizeof *L);
    L->pad_x = 30; L->pad_y = 274; L->pad_r = 22;
    L->up = K_DU; L->down = K_DD; L->left = K_DL; L->right = K_DR;
    ap_add(L, K_L, 26, 198, 20, 11, "L", AP_ROUND, 8);
    ap_add(L, K_Z, 74, 198, 20, 11, "Z", AP_ROUND, 8);
    ap_add(L, K_R, AP_PW - 1 - 26, 198, 20, 11, "R", AP_ROUND, 8);
    ap_add(L, K_START, AP_PW / 2, 230, 24, AP_SYS_RY, "START", AP_SYSTEM, 0);
    ap_add(L, K_A, 202, 386, 26, 26, "A", AP_ROUND, 24);
    ap_add(L, K_B, 150, 364, 21, 21, "B", AP_ROUND, 20);
    ap_add(L, K_CU, 190, 285 - 22, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CD, 190, 285 + 22, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CL, 190 - 22, 285, 11, 11, 0, AP_ROUND, 10);
    ap_add(L, K_CR, 190 + 22, 285, 11, 11, 0, AP_ROUND, 10);
    ap_portrait_extras(L, 230);
    L->hud_y = 211;   /* FPS stats box between L/Z and the D-pad (Debug info makes it taller) */
    gk_set_portrait_picture(0, 180);
    place();
}
/* returns 1 when the buttons or the stick changed; *menu = the menu button was tapped */
static int touch_keys(int *menu) {
    struct ngame_touch_contact c[5];
    int n = gk_poll(c, menu);
    const ap_layout *L = gk_pad();
    unsigned k = 0; int sx = 0, sy = 0, on = 0;
    for (int i = 0; i < n; ++i) {
        int x, y; gk_logical(c[i].x, c[i].y, &x, &y);
        int dx = x - SX, dy = y - SY;
        if (dx * dx + dy * dy <= (SR + 14) * (SR + 14)) {
            on = 1;
            sx = dx * 80 / SFULL; sy = -dy * 80 / SFULL;
            if (sx > 80) sx = 80; if (sx < -80) sx = -80;
            if (sy > 80) sy = 80; if (sy < -80) sy = -80;
            continue;
        }
        k |= ap_input(L, c[i].x, c[i].y);
    }
    /* tilt steering: full stick left or right while the stick is not touched */
    if (gk.tilt == 2) {   /* Arcade's Tilt: Analogue: the stick follows the tilt */
        int a = gk_tilt_analog(80);
        if (a && !on) { sx = a; sy = 0; }
    } else {
        int t = gk_tilt();
        if (t && !on) { sx = t * 80; sy = 0; }
    }
    int changed = k != held || sx != stick_x || sy != stick_y || on != stick_on;
    held = k; stick_x = sx; stick_y = sy; stick_on = on;
    return changed;
}
static const uint16_t *pad_src;
static uint32_t pad_base(int x, int y) {
    if ((unsigned)(x - OX) >= 320u) return 0xff000000u;
#if N64_PIC_COLS
    if (n64_picture_cm) return rgb(pad_src[(x - OX) * 240 + 239 - y]);
#endif
    return rgb(pad_src[y * 320 + (x - OX)]);
}
static void tri(uint32_t *fb, int cx, int cy, int dir, uint32_t c) {   /* 0 up 1 right 2 down 3 left */
    for (int d = 0; d < 5; ++d)
        for (int a = -d; a <= d; ++a) {
            int dx = a, dy = d - 3;
            for (int j = 0; j < dir; ++j) { int t = dx; dx = -dy; dy = t; }
            ap_dot(fb, cx + dx, cy + dy, c);
        }
}
#ifndef N64_PAD_RUNS
#define N64_PAD_RUNS 0
#endif
#if N64_PAD_RUNS
/* N64_PAD_RUNS (landscape): the stick is drawn from runs recorded once (its base and knob,
 * the knob moved by an offset), and every translucent run reads its picture base as one
 * straight stretch of the picture (column order), instead of the shape test and a base call
 * per pixel. The same pixels as ap_shape / ap_replay. */
#if N64_PIC_COLS && N64_BURST_BLIT && defined(__arm__)
#define RUNS_BURST 1
#else
#define RUNS_BURST 0
#endif
static ap_run stick_runs[512];
static int pad_old;   /* N64_PAD_CHECK: 1 = draw the previous way */
static unsigned stick_base_n, stick_n, stick_ok;
static int stick_sx, stick_sy;
static void runs_draw(uint32_t *fb, const ap_run *r, const ap_run *e, int dx, int dy, unsigned keys) {
    for (; r < e; ++r) {
        uint32_t c = keys & r->key ? r->c_on : r->c_off;
        int x = r->x + dx, yt = r->y + dy, n = r->len;
        if ((unsigned)x >= AP_W) continue;
        int i0 = yt > AP_H - 1 ? yt - (AP_H - 1) : 0, i1 = yt + 1 < n ? yt + 1 : n;
        if (i0 >= i1) continue;
        uint32_t *p = fb + x * AP_H + (AP_H - 1 - yt);
        int in = (unsigned)(x - OX) < 320u;
        if ((c >> 24) != 255u && !in) c = ap_blend(0xff000000u, c);
#if RUNS_BURST
        /* the LCD back buffer is Strongly-ordered: build the run, then store 4 words per STM */
        uint32_t t[AP_H + 4];
        if ((c >> 24) == 255u) for (int i = i0; i < i1; ++i) t[i] = c;
#if N64_PIC_COLS
        else if (n64_picture_cm) { const uint16_t *b = pad_src + (x - OX) * 240 + 239 - yt; for (int i = i0; i < i1; ++i) t[i] = ap_blend(rgb(b[i]), c); }
#endif
        else for (int i = i0; i < i1; ++i) t[i] = ap_blend(pad_base(x, yt - i), c);
        uint32_t *o = p + i0; int i = i0;
        for (; i + 4 <= i1; i += 4) st4(&o, t + i);
        for (; i < i1; ++i) *o++ = t[i];
#else
        if ((c >> 24) == 255u) { for (int i = i0; i < i1; ++i) p[i] = c; continue; }
#if N64_PIC_COLS
        if (n64_picture_cm) {
            const uint16_t *b = pad_src + (x - OX) * 240 + 239 - yt;
            for (int i = i0; i < i1; ++i) p[i] = ap_blend(rgb(b[i]), c);
            continue;
        }
#endif
        for (int i = i0; i < i1; ++i) p[i] = ap_blend(pad_base(x, yt - i), c);
#endif
    }
}
static void stick_record(void) {
    ap_rec = stick_runs; ap_rec_cap = 512; ap_rec_n = 0; ap_rec_full = false;
    ap_shape(0, SX, SY, SR, SR, AP_FILL, false);
    stick_base_n = ap_rec_n;
    ap_shape_k(0, SX, SY, 17, 17, 0xb0c8c8c8u, AP_PRESSED, 1u, false);
    stick_n = ap_rec_n; ap_rec = 0;
    stick_ok = !ap_rec_full; stick_sx = SX; stick_sy = SY;
}
#endif
static void draw_stick(uint32_t *fb) {   /* gk_controls calls this after the buttons */
    static const int cdir[4][3] = { {0, -22, 0}, {22, 0, 1}, {0, 22, 2}, {-22, 0, 3} };
    static const unsigned ckey[4] = { K_CU, K_CR, K_CD, K_CL };
    for (int i = 0; i < 4; ++i) tri(fb, CX + cdir[i][0], CY + cdir[i][1], cdir[i][2], held & ckey[i] ? AP_AQUA : 0xffffd23cu);
#if N64_PAD_RUNS
    if (!gk_portrait() && pad_old != 1) {
        if (stick_sx != SX || stick_sy != SY || !stick_n) stick_record();
        if (stick_ok) {
            runs_draw(fb, stick_runs, stick_runs + stick_base_n, 0, 0, 0);
            runs_draw(fb, stick_runs + stick_base_n, stick_runs + stick_n, stick_x * SFULL / 80, -(stick_y * SFULL / 80), (unsigned)!!stick_on);
            return;
        }
    }
#endif
    ap_shape(fb, SX, SY, SR, SR, AP_FILL, false);
    ap_shape(fb, SX + stick_x * SFULL / 80, SY - stick_y * SFULL / 80, 17, 17, stick_on ? AP_PRESSED : 0xb0c8c8c8u, false);
}
#ifdef N64_PAD_CHECK
unsigned n64_pad_check[3];
#endif
static void draw_controls(uint32_t *fb) {
    pad_src = n64_picture;
    gk.draw_extra = draw_stick;
    gk.extra_key = (uint32_t)stick_on | (uint32_t)(stick_x & 0xff) << 1 | (uint32_t)(stick_y & 0xff) << 9;
    ap_pic_x0 = OX; ap_pic_x1 = OX + 320;   /* pad_base is black outside the picture */
#ifdef N64_PAD_CHECK
    /* emulator check: both ways over the same picture, count differing pixels (report "pad") */
    static uint32_t *ca;
    if (!ca) ca = malloc(432u * 240u * 4u);
    if (ca && !gk_portrait() && !pad_old) {
        memcpy(ca, fb, 432u * 240u * 4u);
        int ox = stick_x, oy = stick_y, oo = stick_on; unsigned n = n64_pad_check[1];   /* sweep the knob (clipping included) */
        stick_x = (int)(n % 17u) * 10 - 80; stick_y = (int)(n % 13u) * 13 - 78; stick_on = (int)(n & 1u);
        pad_old = 1; draw_controls(ca);
        unsigned m = 0; for (unsigned i = 0; i < 432u * 240u; ++i) m += ca[i] != fb[i];
        n64_pad_check[2] += m;   /* pixels the controls changed */
        pad_old = 2; draw_controls(fb); pad_old = 0;
        stick_x = ox; stick_y = oy; stick_on = oo;
        unsigned d = 0; for (unsigned i = 0; i < 432u * 240u; ++i) d += ca[i] != fb[i];
        n64_pad_check[0] += d; ++n64_pad_check[1];
        return;
    }
#endif
#if N64_PAD_RUNS
    if (pad_old == 1) { gk_controls(fb, held, pad_base); return; }
    /* gk_controls' landscape replay, with runs_draw for the recorded buttons */
    if (!gk_portrait() && gk_rec.valid && gk_rec.ok && !memcmp(&gk_rec.land, &gk.land, sizeof gk.land)) {
        ap_use(&gk.land); ap_base_fn = pad_base;   /* draw_stick's ap_shape fallback */
        runs_draw(fb, gk_runs, gk_runs + gk_rec.n_draw, 0, 0, held);
        draw_stick(fb);
        runs_draw(fb, gk_runs + gk_rec.n_draw, gk_runs + gk_rec.n, 0, 0, held);
        ap_base_fn = 0;
        return;
    }
#endif
    gk_controls(fb, held, pad_base);
}
#if N64_GL
/* the GL runtime's own per-draw profile (gl2api.c gl2_prof): on only with Debug info, shown as line 4 */
extern uint32_t (*gl2_prof_clock)(void); extern uint32_t gl2_prof[8];
static uint32_t prof_clock(void) { return A->usec(); }
#endif
static void debug_switch(int on) {   /* Debug info: the speed page on exit, and the GL profile */
#if N64_GL
    gl2_prof_clock = on ? prof_clock : 0;
#else
    (void)on;
#endif
}

/* ---------- picker: every .z64 / .v64 / .n64 in /Data/N64 ---------- */
#ifndef N64_ARENA_SMALL
#define N64_ARENA_SMALL 0
#endif
#ifndef N64_ALIAS_READBACK
#define N64_ALIAS_READBACK 0
#endif
#ifndef N64_CPU_PICTURE
#define N64_CPU_PICTURE 0
#endif
#ifndef N64_MK64_FIX
#define N64_MK64_FIX 0
#endif
#ifndef N64_NEVER_SOFT
#define N64_NEVER_SOFT 0
#endif
#ifndef N64_RDRAM_ARENA
#define N64_RDRAM_ARENA 0
#endif
#ifndef N64_NEAR_CLIP
#define N64_NEAR_CLIP 0
#endif
#define DIR "/Data/N64"
#define MAXG 40
static char files[MAXG][100];
static char names[MAXG][48];
static char sizes[MAXG][16];
static unsigned ngames;
static bool is_rom(const char *n) {
    size_t k = strlen(n);
    if (k < 5 || n[0] == '.' || n[k - 4] != '.') return false;
    char a = (char)(n[k - 3] | 32), b = (char)(n[k - 2] | 32), c = (char)(n[k - 1] | 32);
    return (a == 'z' || a == 'v' || a == 'n') && b == '6' && c == '4';
}
static int scan_one(void *arg, const char *name, int is_dir) {
    (void)arg;
    if (is_dir || !is_rom(name) || ngames >= MAXG || strlen(name) >= sizeof files[0]) return 0;
    for (unsigned i = 0; i < ngames; ++i) if (!strcmp(files[i], name)) return 0;   /* NanoEmu lists a folder once per file */
    memcpy(files[ngames++], name, strlen(name) + 1);
    return 0;
}
static void path_of(unsigned i, char *out) { char *p = str(out, DIR "/"); str(p, files[i]); }
static int pick(void) {
    if (nano_fs_list(DIR, scan_one, 0) != 0) { if (gk_arcade()) { gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2; } return -1; }
    /* alphabetical */
    for (unsigned i = 1; i < ngames; ++i)
        for (unsigned j = i; j > 0 && strcmp(files[j - 1], files[j]) > 0; --j) {
            char t[100]; memcpy(t, files[j], 100); memcpy(files[j], files[j - 1], 100); memcpy(files[j - 1], t, 100);
        }
    for (unsigned i = 0; i < ngames; ++i) {
        /* the file name without the extension and without " (Europe) (En,Fr)" tags */
        const char *f = files[i]; size_t k = strlen(f) - 4;
        for (size_t j = 1; j < k; ++j) if (f[j] == '(' && f[j - 1] == ' ') { k = j - 1; break; }
        if (k > sizeof names[0] - 1) k = sizeof names[0] - 1;
        memcpy(names[i], f, k); names[i][k] = 0;
        char p[128]; path_of(i, p);
        nano_file_t *h = nano_fs_open(p);
        if (h) { ui_size_text((uint32_t)nano_fs_size(h), sizes[i]); nano_fs_close(h); }
    }
    if (gk_arcade()) {   /* Arcade chose the game: no picker */
        for (unsigned r = 0; r < ngames; ++r) { char p[128]; path_of(r, p); if (gk_arcade_is(p)) return (int)r; }
        gk_arcade_exit(NGAME_EXIT_NOTFOUND); return -2;
    }
    if (!ngames) return -1;
#if defined(NANO_EMU_FILES_ADDR) && !defined(N64_EMU_PICKER)   /* N64_EMU_PICKER: show the picker in NanoEmu */
#ifndef N64_AUTO_PICK
#define N64_AUTO_PICK 0
#endif
    return N64_AUTO_PICK < ngames ? N64_AUTO_PICK : 0;   /* NanoEmu: no touch input */
#endif
    const char *list[MAXG], *det[MAXG];
    for (unsigned r = 0; r < ngames; ++r) { list[r] = names[r]; det[r] = sizes[r]; }
    int r = ui_menu("Nintendo 64", list, det, (int)ngames);
    return r < 0 ? -2 : r;
}
static void wait_home(uint32_t max_us) {
    nano_input_t in; uint32_t t0 = A->usec();
    do { nano_app_poll_input(&in); A->lcd_service(); } while (in.home_pressed && A->usec() - t0 < 5000000u);
    t0 = A->usec();
    do { nano_app_poll_input(&in); A->lcd_service(); } while (!in.home_pressed && A->usec() - t0 < max_us);
}

/* ---------- main ---------- */
extern uint8_t *n64_save(unsigned kind, uint32_t loaded, uint32_t *size);
static uint8_t *save_eep(uint32_t l, uint32_t *n) { return n64_save(0, l, n); }
static uint8_t *save_sra(uint32_t l, uint32_t *n) { return n64_save(1, l, n); }
static uint8_t *save_fla(uint32_t l, uint32_t *n) { return n64_save(2, l, n); }
static uint8_t *save_mpk(uint32_t l, uint32_t *n) { return n64_save(3, l, n); }
/* "Game.eep", ".sra", ".fla" and ".mpk" beside the game: only the kinds it uses are written */
static void saves_open(int slot) {
    static const struct { const char *ext; gks_region region; } kind[4] = {
        { ".eep", save_eep }, { ".sra", save_sra }, { ".fla", save_fla }, { ".mpk", save_mpk } };
    char p[128], sp[NSV_PATH_MAX];
    path_of((unsigned)slot, p);
    for (unsigned i = 0; i < 4; ++i) if (gks_path(sp, p, kind[i].ext)) gks_add(sp, 0, kind[i].region);
}

int nano_example_main(const struct nanoos_api *api) {
    rpt_mirror_forget_heap();
    A = api;
    ui_init(api, UI_N64);
    gk_init(api, "Nintendo 64", 0);   /* no sound in this port: nothing to silence */
    gk.on_debug = debug_switch; debug_switch(gk.debug);
#ifdef N64_EMU_PROF   /* emulator test builds only: the GL runtime profile (report line 4) without the Debug menu */
    debug_switch(1);
#endif
    fault_install();
    text("NANOOS N64 build " __DATE__ " " __TIME__);
    if (nano_app_init(api) != 0) { text("\nN64 FAIL init\n"); publish(); return 1; }
    {
        int fast = NGAME_API_TABLE(api) >= 25 && api->nand_volume_handoff && api->nand_volume_handoff();
        if (gk_status_screens()) ui_message("Nintendo 64", "Starting", fast ? "Opening disk..." : "Scanning the disk (up to 2 min)...");
    }
    int mrc = nano_fs_mount();
    { uint32_t d[12]; nano_fs_diag(d); text("\nMOUNT rc/stage/detail "); word((uint32_t)mrc); word(d[1]); word(d[2]); }
    publish();
    if (mrc) { text("\nN64 FAIL mount\n"); publish(); ui_message("Nintendo 64", "Could not open the disk", "Press Home"); wait_home(60000000u); return 1; }
    if (gk_status_screens()) ui_message("Nintendo 64", "Starting", "Finding games...");

    int slot = pick();
    if (slot == -1) {
        text("\nN64 FAIL no games\n"); publish();
        ui_message("Nintendo 64", "No games found", "Put .z64 files in /Data/N64, then press Home");
        wait_home(120000000u);
        return 0;
    }
    if (slot < 0) { text("\nN64 quit at picker\n"); publish(); return 0; }
    game_name = names[slot];
    char path[128]; path_of((unsigned)slot, path);
    text("\nGAME "); text(path); publish();

    /* open and check the cartridge */
    cart = nano_fs_open(path);
    if (!cart) { text("\nN64 FAIL open\n"); publish(); ui_message(game_name, "Could not open the file", "Press Home"); wait_home(60000000u); return 1; }
    cart_bytes = (uint32_t)nano_fs_size(cart);
    uint8_t head[4] = {0};
    nano_fs_pread(cart, 0, head, 4);
    cart_swap = head[0] == 0x80 ? 0 : head[0] == 0x37 ? 1 : head[0] == 0x40 ? 2 : 9;
    text("\nCART bytes/order "); word(cart_bytes); word(cart_swap);
    if (cart_swap == 9 || cart_bytes < 4096u || cart_bytes > 64u << 20) {
        text("\nN64 FAIL not a cartridge\n"); publish();
        ui_message(game_name, "This is not an N64 cartridge file", "Press Home"); wait_home(60000000u); return 1;
    }

    /* cartridge cache: all the heap except the core's blocks (4 MB RAM, code cache, stack)
       and about 2.5 MB for the recompiler's block copies, lists and the rest (F-1 ran out at 1.5 MB) */
#if N64_GL
    /* graphics on the MBX unless /Data/N64/SOFTRDP exists (software RDP fallback) */
    { nano_file_t *f = nano_fs_open(DIR "/SOFTRDP"); n64_gpu = f == 0; soft_file = f != 0; if (f) nano_fs_close(f); }
    n64_lcd_back = A->lcd_back;
    if (NGAME_API_TABLE(A) >= 20u) n64_mbx_timings = A->mbx_timings;
#endif
    text(n64_gpu ? "\nVIDEO gpu (gles2n64 HLE)" : "\nVIDEO soft (rokuyon)");
#ifdef GL2_TEXTURE_ARENA_BYTES
    /* 8 MB RDRAM (Expansion Pak: DK64, Majora, Perfect Dark need it) in the game GPU arena
       past the GL textures and the 3 EGL queue buffers, up to the EGL target at 0x09f00000,
       used through the kernel's cached alias (v28+). Without it: 4 MB in the heap. */
    /* Only the games that need it (header ID at 0x3c: DO, ZS, PD): with 8 MB in the arena
       for every game, RR64 lost the GPU on the device (rec 8, rc -3/2). Others keep 4 MB
       in the heap as before. */
    if (NGAME_API_TABLE(A) >= 28u && (A->flags & NGAME_API_MMU)) {
        uintptr_t base = ((0x08a00000u + GL2_TEXTURE_ARENA_BYTES + 0x7ffffu) & ~(uintptr_t)0x7ffffu) + 3u * 0x80000u;
        uint8_t h[8] = {0}, id[8];
        nano_fs_pread(cart, 0x38, h, 8);
        for (unsigned i = 0; i < 8; ++i) id[i] = h[cart_swap == 1 ? i ^ 1u : cart_swap == 2 ? i ^ 3u : i];
        int need8 = (id[4] == 'D' && id[5] == 'O') || (id[4] == 'Z' && id[5] == 'S') || (id[4] == 'P' && id[5] == 'D');
        n64_gpu_alias = 0x40000000u;
        /* With the 12 MB texture arena the 8 MB reach past 0x09f00000, over the EGL static
           target: that is only drawn for pbuffer surfaces and FBO passes, and nano_ogl draws
           to the window surface (the queue buffers) and has no FBOs. */
        if (need8 && base + (8u << 20) <= 0x0a000000u) {
            n64_ram_ext = (uint8_t *)(base + n64_gpu_alias); n64_ram_bytes = 8u << 20;
        }
        /* N64_RDRAM_ARENA: the 4 MB games too (the heap it frees holds the 8 MB dynarec cache) */
        else if (N64_RDRAM_ARENA && base + (4u << 20) <= 0x09f00000u) n64_ram_ext = (uint8_t *)(base + n64_gpu_alias);
    }
#endif
    text("\nRDRAM bytes/at "); word(n64_ram_bytes); word((uint32_t)(uintptr_t)n64_ram_ext);
    uint32_t hu, hf, hl, hb; nano_heap_stats(&hu, &hf, &hl, &hb);
    /* the GPU path also needs the texture cache's buffers and the GL scratch (~1 MB) */
    uint32_t reserve = n64_core_bytes() + (5u << 19) + (n64_gpu ? (1u << 20) : 0u), budget = hf > reserve ? hf - reserve : 0;
    unsigned want = (cart_bytes + 32767u) / 32768u, cap = budget / (32768u + 64u);
    text("\nHEAP used/free/largest "); word(hu); word(hf); word(hl); text("pages want/cap "); word(want); word(cap); publish();
    if (!n64_cache_init(cap)) { text("\nN64 FAIL cache\n"); publish(); ui_message(game_name, "Not enough memory", "Press Home"); wait_home(60000000u); return 1; }
    /* fill it now while showing progress, so the game rarely waits for the disk */
    unsigned fill = want < n64_cache_cap() ? want : n64_cache_cap();
    uint32_t t0 = A->usec(), shown = 0;
    for (unsigned i = 0; i < fill && !n64_error; ++i) {
        n64_cache_load(i);
        if (A->usec() - shown > 250000u || i + 1 == fill) {
            char l[48], *p = str(l, "Loading cartridge ");
            p = dec(p, (i + 1) * 32u / 1024u); p = str(p, " of "); p = dec(p, cart_bytes >> 20); str(p, " MB");
            if (gk_status_screens()) ui_message(game_name, l, fill < want ? "Large game: the rest is read while playing" : "Home quits");
            shown = A->usec();
        }
    }
    text("\nPRELOAD pages/us/bytes "); word(n64_cache_pages()); word(A->usec() - t0); word(read_bytes);
    nano_heap_stats(&hu, &hf, &hl, &hb); text("\nHEAP after used/free "); word(hu); word(hf); publish();

    n64_usec = A->usec;
#if N64_GL && defined N64_TEST_NO_OFFSCREEN_SKIP
    nano_gl_skip_offscreen = 0;
#endif
    if (!n64_open()) {
        text("\nN64 FAIL boot error "); word(n64_error); publish();
        ui_message(game_name, "The game would not start", "Press Home"); wait_home(60000000u);
        n64_close(); nano_fs_close(cart); return 1;
    }
    saves_open(slot);
    text("\nGPU on/rc "); word((uint32_t)n64_gpu); word((uint32_t)n64_gpu_rc);
    text("diag "); for (int i = 0; i < 9; ++i) word(nano_gl_diag[i]); publish();
    const int pal = n64_pal();
    text(pal ? "\nREGION PAL" : "\nREGION NTSC"); publish();
    layout();
    unsigned mhz = ap_cpu_mhz();

    /* run: slices of emulation, touch read between slices; the screen is redrawn
       when the game's picture changed or a control changed */
    uint32_t started = A->usec(), emu_us = 0, draw_us = 0, presents = 0, slices = 0;
    uint32_t m_t = started, m_p = 0, m_v = 0, fps10 = 0, speed = 0, last_report = started;
    uint32_t first_picture_us = 0;
    /* per-picture time split over the last second (ms x10): CPU, RSP, RDP, VI, draw */
    uint32_t s_emu = 0, s_draw = 0, s_rsp = 0, s_rdp = 0, s_vi = 0, split[5] = {0};
    static char split_line[64];
    /* second Debug line: which video path and why, clock, CPU core mode, GPU trouble counters */
    static char diag_line[96], gl_line[128], gp_line[96];
    uint32_t s_gp[8] = {0};
    uint32_t s_gtu = 0, s_gup = 0, s_wait = 0, s_glf = 0, s_gld = 0, s_gst = 0, s_gdr = 0, s_gcp = 0, s_gtx = 0, s_gsw = 0, s_gtc = 0;
    unsigned shown_pictures = ~0u, last_hud_fps = ~0u, redraw = 0;
    int controls_changed = 1;
    for (;;) {
        nano_input_t in;
        nano_app_poll_input(&in);
        if (in.home_pressed) break;
        int menu = 0;
        if (touch_keys(&menu)) controls_changed = 1;
        if (menu) {
            uint32_t q0 = A->usec();
            if (gk_menu() == GK_EXIT) break;
            uint32_t away = A->usec() - q0;
            started += away; last_report += away;   /* the pause is not play time */
            m_t = A->usec(); m_p = n64_pictures; m_v = n64_frames;
            place(); controls_changed = 1; redraw = 3;
            continue;
        }
        { static unsigned polled; if (polled != n64_frames) { polled = n64_frames; gks_poll(); } }
        unsigned keys = held;
#ifdef NANO_EMU_FILES_ADDR
        {   /* NanoEmu has no touch: press Start, then A, now and then to get past the menus */
            unsigned v = n64_frames % 150u;
#ifdef N64_EMU_NO_INPUT   /* attract-mode runs: press nothing */
            v = 200u; if (0)
#endif
#ifdef N64_EMU_AUTO_END   /* after this frame: hold A only (MK64: drive instead of pausing) */
            if (n64_frames > N64_EMU_AUTO_END) keys |= K_A; else
#elif defined N64_EMU_PRESS_END   /* profiling runs: from this VI on, hold A (accelerate) and stop pausing */
#ifdef N64_EMU_PULSE_FROM   /* ...and from this VI on, tap A instead (past the results screens) */
            if (n64_frames > N64_EMU_PULSE_FROM) { if (n64_frames % 40u < 20u) keys |= K_A; } else
#endif
            if (n64_frames > N64_EMU_PRESS_END) keys |= K_A; else
#endif
            {
            if (n64_frames > 300u && v < 12u) keys |= K_START;
            if (n64_frames > 300u && v >= 75u && v < 87u) keys |= K_A;
            }
        }
#endif
        n64_keys(keys, stick_x, stick_y);

        n64_picture_cm_ok = (uint8_t)!gk_portrait();   /* the GPU copy's picture order (N64_PIC_COLS) */
#if N64_PIC_COLS
        n64_out_fb = out_fb;
#endif
        uint32_t a = A->usec(), p0 = n64_pictures;
#if N64_HOME_POLL   /* off by default: Home is also read inside the slice (every 8 ms at most). A picture can
                      take 50 ms or more, so a short press between two reads is missed. Not shown to matter in
                      NanoEmu, and its cost on the iPod is not measured */
        uint32_t hp = a; int home_seen = 0;
        while (n64_pictures == p0 && !n64_error && A->usec() - a < 40000u) {
            n64_step(4096);
            uint32_t hn = A->usec();
            if (hn - hp >= 8000u) { hp = hn; if (A->input_poll && (A->input_poll() & NGAME_HOME)) { home_seen = 1; break; } }
        }
        if (home_seen) break;
#else
        while (n64_pictures == p0 && !n64_error && A->usec() - a < 40000u) n64_step(4096);
#endif
        uint32_t b = A->usec();
        emu_us += b - a; ++slices;
        if (n64_error) break;
        if (!first_picture_us && n64_pictures) first_picture_us = b - started;

        /* one-second meter */
        if (b - m_t >= 1000000u) {
            uint32_t dt = b - m_t;
            fps10 = (uint32_t)(((uint64_t)(n64_pictures - m_p) * 10000000u + dt / 2) / dt);
            speed = (uint32_t)(((uint64_t)(n64_frames - m_v) * 100000000u / (pal ? 50u : 60u) + dt / 2) / dt);
            {   uint32_t np = n64_pictures - m_p ? n64_pictures - m_p : 1u;
                uint32_t e = emu_us - s_emu, r = n64_us_rsp - s_rsp, d = n64_us_rdp - s_rdp, v = n64_us_vi - s_vi;
                uint32_t c = e > r + d + v ? e - r - d - v : 0;
                split[0] = c / np / 100u; split[1] = r / np / 100u; split[2] = d / np / 100u;
                split[3] = v / np / 100u; split[4] = (draw_us - s_draw) / np / 100u;
                s_emu = emu_us; s_draw = draw_us; s_rsp = n64_us_rsp; s_rdp = n64_us_rdp; s_vi = n64_us_vi;
                char *q = str(split_line, n64_gpu ? "gpu ms cpu " : "ms cpu "); q = tenths(q, split[0]); q = str(q, " rsp "); q = tenths(q, split[1]);
                q = str(q, " rdp "); q = tenths(q, split[2]); q = str(q, " vi "); q = tenths(q, split[3]);
                q = str(q, " draw "); tenths(q, split[4]);
                /* line 2: video path and why, CPU clock, CPU core. "GPU", "SOFT:file" (SOFTRDP file),
                 * "SOFT:open<rc>" (GL would not start), "SOFT:fail<n>" (gave up: 1 readbacks, 2 recoveries) */
                q = str(diag_line, n64_gpu ? "GPU" : soft_file ? "SOFT:file" : nano_gl_failed ? "SOFT:fail" : "SOFT:open");
                if (!n64_gpu && !soft_file) { int v = nano_gl_failed ? nano_gl_failed : n64_gpu_rc; if (v < 0) { *q++ = '-'; v = -v; } q = dec(q, (uint32_t)v); }
#if N64_GL
                /* build options (bits: 1 ARENA_SMALL, 2 ALIAS_READBACK, 4 CPU_PICTURE, 8 MK64_FIX),
                 * alias readback state/mismatches, r8 = 8 MB RDRAM: first, so they stay on screen */
                q = str(q, " o"); q = dec(q, (N64_ARENA_SMALL ? 1u : 0u) | (N64_ALIAS_READBACK ? 2u : 0u) | (N64_CPU_PICTURE ? 4u : 0u) | (N64_MK64_FIX ? 8u : 0u) | (N64_NEVER_SOFT ? 16u : 0u) | (N64_RDRAM_ARENA ? 32u : 0u) | (N64_NEAR_CLIP ? 64u : 0u));
                q = str(q, " al"); q = dec(q, nano_gl_alias[0]); q = str(q, "/"); q = dec(q, nano_gl_alias[1]);
                if (n64_ram_bytes > (4u << 20)) q = str(q, " r8"); else if (n64_ram_ext) q = str(q, " r4");
                q = str(q, " t"); q = dec(q, n64_tc_mb());
#endif
                q = str(q, " "); q = dec(q, mhz); q = str(q, "MHz ");
                { unsigned em = n64_emumode(); q = str(q, em == 2u ? "dynarec" : em == 1u ? "interp1" : "interp0"); }
                {   /* MIPS work per picture: thousands of count cycles not skipped as idle, and idle % */
                    static uint32_t s_ct, s_ci, s_lk;
                    uint32_t ct = n64_cyc_total - s_ct, ci = n64_cyc_idle - s_ci, lk = n64_dyn_stats[6] - s_lk;
                    s_ct = n64_cyc_total; s_ci = n64_cyc_idle; s_lk = n64_dyn_stats[6];
                    q = str(q, " mc "); q = dec(q, (ct - (ci < ct ? ci : ct)) / np / 1000u);
                    q = str(q, " id "); q = dec(q, ct ? (uint32_t)((uint64_t)ci * 100u / ct) : 0u); q = str(q, "%");
                    q = str(q, " lk "); q = dec(q, lk / np);   /* dynamic_linker calls per picture */
                    if (n64_mk64_noaudio) { q = str(q, " na "); q = dec(q, n64_mk64_noaudio); } }
                /* kernel API table version, and whether it runs with the MMU and D-cache on */
                q = str(q, " api "); q = dec(q, NGAME_API_TABLE(A)); q = str(q, (A->flags & NGAME_API_MMU) ? " mmu" : " NOMMU");
                gl_line[0] = 0;
#if N64_GL
                {   int rc = gl2_egl_last_rc;
                    q = str(q, " rec "); q = dec(q, gl2_egl_recoveries()); q = str(q, " bad "); q = dec(q, nano_gl_bad[0]);
                    q = str(q, " rc "); if (rc < 0) { *q++ = '-'; rc = -rc; } q = dec(q, (uint32_t)rc); q = str(q, "/"); q = dec(q, (uint32_t)gl2_egl_last_site);
                    /* line 3, per GL frame in the last second: draws, GL state/draw call ms, frame-end
                     * wait ms (avg/max), copy-out ms, texture loads per second, row readbacks */
                    uint32_t nf = nano_gl_frames - s_glf ? nano_gl_frames - s_glf : 1u;
                    q = str(gl_line, "gl d "); q = dec(q, (nano_gl_draws - s_gld) / nf);
                    q = str(q, " st "); q = tenths(q, (nano_gl_us_state - s_gst) / nf / 100u);
                    q = str(q, " tu "); q = tenths(q, (nano_gl_us_tu - s_gtu) / nf / 100u); q = str(q, " up "); q = tenths(q, (nano_gl_us_up - s_gup) / nf / 100u);
                    q = str(q, " dr "); q = tenths(q, (nano_gl_us_draw - s_gdr) / nf / 100u);
                    q = str(q, " w "); q = dec(q, (nano_gl_us_wait - s_wait) / nf / 1000u); q = str(q, "/"); q = dec(q, nano_gl_wait_max / 1000u);
                    {   /* triangle draws outside st/dr: vertex gather+clip, fold+program+state calls */
                        static uint32_t s_gvx, s_gfd, s_gsv;
                        q = str(q, " vx "); q = tenths(q, (nano_gl_us_vtx - s_gvx) / nf / 100u);
                        q = str(q, " fd "); q = tenths(q, (nano_gl_us_fold - s_gfd) / nf / 100u);
                        q = str(q, " gv "); q = tenths(q, (nano_gsp_us_vertex - s_gsv) / nf / 100u);   /* gSP vertex transform/light/clip */
                        s_gvx = nano_gl_us_vtx; s_gfd = nano_gl_us_fold; s_gsv = nano_gsp_us_vertex; }
                    q = str(q, " cp "); q = tenths(q, (nano_gl_us_copy - s_gcp) / nf / 100u);
                    q = str(q, " tx "); q = dec(q, nano_gl_tex_loads - s_gtx);
                    /* texture switches per GL frame / the bind+parameter GL calls they made */
                    q = str(q, " sw "); q = dec(q, (nano_gl_tex_switch - s_gsw) / nf); q = str(q, "/"); q = dec(q, (nano_gl_tex_calls - s_gtc) / nf);
                    s_gsw = nano_gl_tex_switch; s_gtc = nano_gl_tex_calls;
                    q = str(q, " rw "); q = dec(q, nano_gl_soft);
                    /* last failed GPU scene: TA wait/ISP wait/render ms (a full ISP wait = timeout, short = overflow or error) */
                    if (nano_gl_failtm[3]) { q = str(q, " F "); q = dec(q, nano_gl_failtm[0] / 1000u); q = str(q, "/"); q = dec(q, nano_gl_failtm[1] / 1000u); q = str(q, "/"); q = dec(q, nano_gl_failtm[2] / 1000u); }
                    s_wait = nano_gl_us_wait; s_glf = nano_gl_frames; nano_gl_wait_max = 0; s_gld = nano_gl_draws;
                    s_gtu = nano_gl_us_tu; s_gup = nano_gl_us_up; s_gst = nano_gl_us_state; s_gdr = nano_gl_us_draw; s_gcp = nano_gl_us_copy; s_gtx = nano_gl_tex_loads;
                    /* line 4 (Debug info): GL runtime per GL frame, ms: packet submit (FIFO), texture units,
                     * header build, convert+stream, vertex gather/convert, build inputs; draws */
                    {   static const unsigned ix[6] = { 0, 1, 2, 3, 6, 7 }; static const char *nm[6] = { "gp sub ", " tu ", " hd ", " str ", " cv ", " bi " };
                        char *g = gp_line;
                        for (unsigned i = 0; i < 6u; ++i) { g = str(g, nm[i]); g = tenths(g, (gl2_prof[ix[i]] - s_gp[ix[i]]) / nf / 100u); }
                        g = str(g, " n "); g = dec(g, (gl2_prof[4] - s_gp[4]) / nf);
                        for (unsigned i = 0; i < 8u; ++i) s_gp[i] = gl2_prof[i];
                        if (!gl2_prof_clock) gp_line[0] = 0; }
                    if (!n64_gpu) gl_line[0] = gp_line[0] = 0; }
#endif
            }
            m_t = b; m_p = n64_pictures; m_v = n64_frames;
        }
        gk_meter_count(n64_frames, presents, pal ? 5000u : 6000u);   /* FPS stats: game = VIs run, screen = presents */
        if (n64_pictures != shown_pictures || controls_changed || redraw || (gk.fps && gk_meter.gen != last_hud_fps)) {
            if (redraw) --redraw;
            wait_ready();
            uint32_t *fb = A->lcd_back();
#if N64_PIC_COLS
            if (n64_picture_cm) { if (gk_portrait()) blit_p43_cm(fb, n64_picture); else { if (n64_out_done != fb || n64_pictures == shown_pictures) blit_cm(fb, n64_picture); CLEAR_SIDES(fb); } }
            else
#endif
            if (gk_portrait()) gk_blit_p43(fb, n64_picture, 320, 0, 180);
            else {
                blit(fb, n64_picture);
                ap_clear_outside(fb, OX, 0, 320, 240);
            }
            draw_controls(fb);
            gk_hud_meter(fb);
            if (gk.debug && split_line[0]) {
                if (gk_portrait()) { gk_text(fb, &f_small, 4, 184, split_line, 0xffff00u, 0); gk_text(fb, &f_small, 4, 198, diag_line, 0xffff00u, 0); gk_text(fb, &f_small, 4, 212, gl_line, 0xffff00u, 0); gk_text(fb, &f_small, 4, 226, gp_line, 0xffff00u, 0); }
                else { gk_text(fb, &f_small, OX + 2, 2, split_line, 0xffff00u, 0); gk_text(fb, &f_small, OX + 2, 16, diag_line, 0xffff00u, 0); gk_text(fb, &f_small, OX + 2, 30, gl_line, 0xffff00u, 0); gk_text(fb, &f_small, OX + 2, 44, gp_line, 0xffff00u, 0); }
            }
            present(); n64_out_done = 0;
            draw_us += A->usec() - b; ++presents;
            shown_pictures = n64_pictures; last_hud_fps = gk_meter.gen;
            controls_changed = 0;
        }
        if (b - last_report >= 5000000u) {
            unsigned keep = used;
            text("\nRUN secs "); word((b - started) / 1000000u); text("VI "); word(n64_frames); text("pictures "); word(n64_pictures);
            text("fps10 "); word(fps10); text("speed% "); word(speed); text("pc "); word(n64_pc());
            text("banks "); word(n64_bank_count); text("rom reads/evict "); word(n64_rom_reads); word(n64_rom_evictions);
            text("emu/draw us "); word(emu_us); word(draw_us); text("presents "); word(presents);
            text("rsp/rdp/vi us "); word(n64_us_rsp); word(n64_us_rdp); word(n64_us_vi); text(split_line); text(" | "); text(diag_line); text(" | "); text(gl_line); text(" | "); text(gp_line);
            if (nano_gl_failed) { text(" GLFAIL "); word((uint32_t)nano_gl_failed); }
            if (n64_gpu) { text(" gl f/d/t "); word(nano_gl_frames); word(nano_gl_draws); word(nano_gl_tris);
                unsigned nz = 0; for (unsigned i = 0; i < 320u * 240u; ++i) nz += n64_picture[i] != 0; text("lit "); word(nz); word(n64_picture[n64_picture_cm ? 160 * 240 + 119 : 120 * 320 + 160]);
                text(" st/dr us tex "); word(nano_gl_us_state); word(nano_gl_us_draw); word(nano_gl_tex_loads); text(" rows "); word(nano_gl_soft); text(" wait/copy us "); word(nano_gl_us_wait); word(nano_gl_us_copy);
                text(" probe "); for (int i = 0; i < 8; ++i) word(nano_gl_probe[i]); }
            text(" dyn "); for (unsigned i = 0; i < 8u; ++i) word(n64_dyn_stats[i]);
            text(" geo "); for (unsigned i = 0; i < 10u; ++i) word(nano_gl_geo[i]);
            text(" cmb "); for (unsigned i = 0; i < 10u; ++i) word(nano_gl_cmb[i]);
            text(" tmemo "); word(nano_tex_memo_skips); word(nano_tmem_gen);
            {   extern unsigned nano_gl_fs[4];   /* display lists drawn, skipped (N64_FRAMESKIP), direct-out pictures, deferred frame ends */
                text(" fs "); word(nano_gl_fs[0]); word(nano_gl_fs[1]); word(nano_gl_fs[2]); word(nano_gl_fs[3]); }
#ifdef N64_PAD_CHECK
            text(" pad "); word(n64_pad_check[0]); word(n64_pad_check[1]); word(n64_pad_check[2]);
#endif
#if N64_GL
            {   /* GL runtime packet headers (gl2api.c): words sent, part words, full headers, deltas */
                extern uint32_t gl2_prof2[8], gl2_delta_headers;
                text(" hdr "); word(gl2_prof2[4]); word(gl2_prof2[5]); word(gl2_prof2[6]); word(gl2_prof2[7]); }
#if GL2_CLIENT_ASYNC
            {   extern uint32_t gl2_client_async_stats[4], gl2_client_async_on;   /* queued draws, queued words, ring syncs, on, synchronous packets */
                text(" aq "); for (unsigned i = 0; i < 3u; ++i) word(gl2_client_async_stats[i]); word(gl2_client_async_on); word(gl2_client_async_stats[3]); }
#endif
#if N64_MERGE_DRAWS
            {   extern unsigned nano_gl_merged;   /* triangle draws appended to the previous GL draw */
                text(" mg "); word(nano_gl_merged); }
#endif
#endif
            nano_gl_geo[0] = nano_gl_geo[1] = nano_gl_geo[2] = nano_gl_geo[5] = 0;
            if (nano_gl_bad[0] || nano_gl_bad[3]) { text(" glbad"); for (unsigned i = 0; i < 8u; ++i) word(nano_gl_bad[i]); }
            publish();
            used = keep;
            last_report = b;
        }
    }
    uint32_t total = A->usec() - started;
    gks_flush();
    text("\nEND secs "); word(total / 1000000u); text("VI "); word(n64_frames); text("pictures "); word(n64_pictures);
    text("pc "); word(n64_pc()); text("error "); word(n64_error); text("first_picture_us "); word(first_picture_us);
    text("rom reads/evict/read_us "); word(n64_rom_reads); word(n64_rom_evictions); word(read_us);
    text("emu/draw us "); word(emu_us); word(draw_us); text("presents "); word(presents); text("slices "); word(slices);
    text("gfx tasks "); word(n64_gfx_tasks);
    text("gl frames/draws/tris/rowread "); word(nano_gl_frames); word(nano_gl_draws); word(nano_gl_tris); word(nano_gl_soft);
    text("rsp/rdp/vi us "); word(n64_us_rsp); word(n64_us_rdp); word(n64_us_vi); text(n64_gpu ? "gpu " : "soft "); text(split_line);
    if (nano_gl_failed) { text(" GL fell back to soft, reason "); word((uint32_t)nano_gl_failed); }
    if (nano_gl_bad[0] || nano_gl_bad[3]) { text(" glbad"); for (unsigned i = 0; i < 8u; ++i) word(nano_gl_bad[i]); }
    { const char *lg = n64_log(); if (*lg) { text("\nCORE LOG\n"); text(lg); } }
    text(n64_frames >= 60 && n64_pictures && !n64_error ? "\nN64 PASS\n" : "\nN64 FAIL run\n");
    publish();
    if (gk.debug) {   /* speed page (Debug info on), so a photo carries the numbers */
        static char sl[7][64]; const char *sv[7]; char *q;
        uint32_t ms = total / 1000u ? total / 1000u : 1u;
        q = str(sl[0], game_name);
        q = str(sl[1], "pictures per second "); tenths(q, (uint32_t)((uint64_t)n64_pictures * 10000u / ms));
        q = str(sl[2], "game speed "); q = dec(q, (uint32_t)((uint64_t)n64_frames * 100000u / (pal ? 50u : 60u) / ms)); str(q, "% of a real N64");
        q = str(sl[3], "video frames "); q = dec(q, n64_frames); q = str(q, "  changed "); dec(q, n64_pictures);
        q = str(sl[4], "seconds "); q = dec(q, total / 1000000u); q = str(q, "  CPU "); q = dec(q, mhz); str(q, " MHz");
        q = str(sl[5], "cartridge reads "); q = dec(q, n64_rom_reads); q = str(q, "  N64 pc "); hex8(q, n64_pc());
        q = str(sl[6], n64_error ? "The core stopped: error " : "Press Home to quit"); if (n64_error) dec(q, n64_error);
        for (int i = 0; i < 7; ++i) sv[i] = sl[i];
        ui_lines("Nintendo 64 speed", sv, 7, n64_error ? 0xd01010u : 0x0a60ffu);
        wait_home(120000000u);
    }
    n64_close();
    nano_fs_close(cart);
    return 0;
}
