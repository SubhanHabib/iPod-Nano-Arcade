/* NanoOS N64: the interface between the Mupen64Plus core (new_dynarec, cxd4 RSP,
 * rokuyon software RDP) and the app. Same calls as the rokuyon build, plus
 * n64_core_bytes (heap the core takes when the cache is set up) and n64_log. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* supplied by the app */
void *n64_alloc(unsigned size);
void n64_free(void *p);
unsigned n64_cart_size(void);
bool n64_read_at(unsigned offset, void *dest, unsigned bytes);
/* the core */
int n64_open(void);                       /* 1 = running */
void n64_step(unsigned cycles);           /* runs to the next video interrupt */
void n64_keys(unsigned buttons, int x, int y);
void n64_close(void);
int n64_pal(void);                        /* 50 Hz cartridge */
extern unsigned n64_frames;               /* video interrupts */
extern unsigned n64_pictures;             /* video interrupts whose picture changed */
extern unsigned n64_bank_count, n64_error;
extern uint16_t *n64_picture;             /* RGB565, 320x240 (heap, set by n64_cache_init) */
/* N64_PIC_COLS: n64_picture_cm 1 = the picture is stored in the landscape panel's order,
 * column x then row 239 - y (picture(x, y) = n64_picture[x * 240 + 239 - y]), so the GPU copy and
 * the landscape blit are straight runs; 0 = rows of 320. The app sets n64_picture_cm_ok in
 * landscape; the GPU copy uses the column order only then. */
extern uint8_t n64_picture_cm, n64_picture_cm_ok;
/* N64_DIRECT_OUT: the app's n64_out_fb (landscape only, else 0) waits for the LCD back buffer
 * and returns it; the GPU copy then also stores the picture there (columns OX.., full 8-bit
 * colour) and sets n64_out_done to that buffer, so the app skips its own blit for it. */
extern uint32_t *(*n64_out_fb)(void);
extern uint32_t *n64_out_done;
/* cartridge page cache (32 KiB pages): set up after the size is known, then fill.
 * n64_cache_init first takes the core's own blocks (n64_core_bytes in all). */
unsigned n64_core_bytes(void);
unsigned n64_tc_mb(void);   /* dynarec cache MB (engine TC_BITS) */
int n64_cache_init(unsigned max_pages);
int n64_cache_load(unsigned page);
unsigned n64_cache_pages(void), n64_cache_cap(void);
extern unsigned n64_rom_reads, n64_rom_evictions;
uint32_t n64_pc(void);
int n64_rsp_running(void);
const char *n64_log(void);                /* core messages, newest last */
extern unsigned n64_gfx_tasks, n64_tc_used;
/* time split (microseconds, running totals): set n64_usec before n64_open.
 * rsp = RSP tasks without the RDP work they start; rdp = RDP lists; vi = picture
 * scan-out (GPU path: frame end + readback). CPU = time in n64_step minus these. */
extern uint32_t (*n64_usec)(void);
extern uint32_t n64_us_rsp, n64_us_rdp, n64_us_vi;
/* graphics path, chosen before n64_open: 0 software RDP (LLE RSP + rokuyon),
 * 1 GPU (gles2n64 display-list HLE drawing with NanoOS GLES2 on the MBX) */
extern int n64_gpu;                       /* 1: HLE graphics on the MBX (set before n64_open) */
extern int n64_gpu_rc;                    /* GL start: 1 direct readback, 2 row readback, <1 failed */
extern uint32_t *(*n64_lcd_back)(void);
extern unsigned nano_gl_frames, nano_gl_draws, nano_gl_tris, nano_gl_soft;
extern uint32_t nano_gl_diag[9];
extern unsigned nano_gl_bad[8];
extern unsigned n64_dyn_stats[8];
extern uint32_t n64_mk64_noaudio;               /* Mario Kart 64 audio-task skip: 0 off, 1 armed, 2+ patched */
extern uint32_t n64_cyc_total, n64_cyc_idle;   /* MIPS count cycles run / skipped in idle loops */
extern unsigned nano_gl_geo[10];
extern unsigned nano_gl_alias[2];
extern unsigned nano_gl_failtm[4];
extern void (*n64_mbx_timings)(uint32_t out[12]);
extern unsigned nano_gl_wait_max;
extern unsigned nano_gl_probe[8];
extern int nano_gl_skip_offscreen;   /* set before n64_open */
/* RDRAM: n64_ram_bytes (4 MB default); with n64_ram_ext set (before n64_cache_init) the core
 * uses that block instead of the heap: the app points it at 8 MB of the cached alias of the
 * unused GPU arena so Expansion Pak games boot. n64_gpu_alias: the alias offset, 0 = none. */
extern uint8_t *n64_ram_ext;
extern unsigned n64_ram_bytes;
extern uintptr_t n64_gpu_alias;
unsigned n64_emumode(void);
extern int nano_gl_failed;   /* GL path gave up; see nano_ogl.cpp */
extern unsigned nano_gl_us_state, nano_gl_us_draw, nano_gl_tex_loads, nano_gl_us_wait, nano_gl_us_copy;
extern unsigned nano_gl_us_vtx, nano_gl_us_fold;
extern unsigned nano_gsp_us_vertex;   /* gSP.cpp: gSPVertex/CIVertex/DMAVertex time (Debug line 3 gv) */
extern unsigned nano_gl_us_tu, nano_gl_us_up;
extern unsigned nano_gl_tex_switch, nano_gl_tex_calls;   /* texture switches, and the bind/parameter GL calls they made */
#ifdef __cplusplus
}
#endif
