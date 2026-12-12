/* PS1 GPU primitives on the iPod nano 7G's PowerVR MBX Lite through NanoOS gl2_nano.
 *
 * Replaces unai's renderer_do_cmd_list (glue.c calls ps1gpu_cmd_list). Polygons, rectangles and
 * fills inside the current draw area are collected into one "scene": an offscreen ARGB8888 target
 * the size of the draw area, transposed (target column = PS1 y, row = PS1 x) because gl2_nano
 * targets are at most 240 wide and 432 tall. The scene starts from a fill that covers the area or
 * from the area's VRAM contents (a texture). It is rendered and written back to VRAM (only the
 * pixels drawn) when gpulib needs VRAM (renderer_flush_queues: transfers, copies, scanout), when
 * the draw area changes, before a CPU command, or when a primitive samples what the scene draws.
 *
 * Textures: one 2048x2048 ARGB1555 atlas (64 slots of 256x256). A slot holds one texture page as
 * seen through one CLUT, texture window and alpha variant, converted lazily in 32x32 blocks
 * (twiddled, so a block is 2 KB of contiguous memory). VRAM writes invalidate overlapping slots.
 * There is no alpha test (gl2 drops `discard`), so PS1 transparency is done with blending and
 * 1-bit texture alpha: A (every non-zero texel), N (non-zero texels without the STP bit),
 * S (texels with STP), M (white where STP). Fragment = texture * colour * 2.
 *
 * Not done on the GPU (flush, then unai draws into VRAM): lines, mask bit (E6), draw areas
 * larger than 432x240, fills outside the draw area, sprites wrapping a texture page.
 * A GPU fault switches back to unai for good. No dithering. Texture flip bits are ignored.
 *
 * Auto mode (the default): the renderer is picked per frame by measured cost. Both renderers' time
 * (command lists and scene flushes) is summed every frame; the chosen ("home") one runs, and every
 * so often the other is tried for a few frames (a probe). The cheaper one becomes home. A sudden rise
 * in the home renderer's cost (a new game screen) starts a probe at once. 2D screens, FMV and menus
 * end up on unai when unai is cheaper there, 3D on the MBX when it is cheaper. */
#include "gl2prefix.h"
#include "gl2api.h"
/* prefix macros stay on: glXxx(#include "gl2prefix_undef.h"C, ...) = gl2x_glXxx */
#include "gl2nano.h"
#include "memmap.h"
#include "ps1_gpu.h"
#include <string.h>

extern const unsigned char cmd_lengths[256];
extern struct ps1gpu_gpulib_head { uint32_t regs[16]; uint16_t *vram; } gpu;   /* gpulib's struct psx_gpu, first fields */
/* VRAM row pitch in pixels: 1024, or more when the library pads rows (gpulib/gpu_vram.h).
   Weak, so a library without it links and means 1024. */
extern const unsigned gpulib_vram_pitch __attribute__((weak));
static inline unsigned vram_pitch(void) { return &gpulib_vram_pitch ? gpulib_vram_pitch : 1024u; }
int  __real_renderer_do_cmd_list(uint32_t *, int, uint32_t *, int *, int *, int *);
void __real_renderer_sync_ecmds(uint32_t *);
void __real_renderer_update_caches(int, int, int, int, int);
void __real_renderer_flush_queues(void);

#define GL_ZERO 0u
#define GL_ONE 1u
#define GL_SRC_ALPHA 0x302u
#define GL_ONE_MINUS_SRC_ALPHA 0x303u
#define GL_ONE_MINUS_DST_COLOR 0x307u

/* game GPU arena (0x08a00000..0x0a000000) */
#define ARENA   ((void *)0x08a00000u)          /* gl2 managed textures (unused, required) */
#define TARGET  ((uint32_t *)0x08b00000u)      /* 240x432 ARGB8888 max */
#define TARGET2 ((uint32_t *)0x08b80000u)      /* PS1GPU_QUEUE: the second tile target (0x65400 bytes) */
#ifndef PS1GPU_QUEUE
#define PS1GPU_QUEUE 1   /* tiles in two targets: the MBX draws one while the CPU sends the next and writes back the last */
#endif
#define BGTEX   ((uint16_t *)0x08c00000u)      /* 512x512 ARGB1555: the draw area's VRAM */
#define BGTEX2  ((uint16_t *)0x08c80000u)      /* PS1GPU_BG_KEEP: the second (double-buffered) area */
#ifndef PS1GPU_FILL_CLEAR
#define PS1GPU_FILL_CLEAR 0   /* a scene over a CPU-filled area starts from the fill colour, not a VRAM upload */
#endif
#ifndef PS1GPU_BG_KEEP
#define PS1GPU_BG_KEEP 0
#endif
#ifndef PS1GPU_LAZY_BG
#define PS1GPU_LAZY_BG 1   /* a scene that starts from VRAM converts the area at its flush, and not at all when fills cover the area */
#endif
#define ATLAS   ((uint16_t *)0x09000000u)      /* 2048x2048 ARGB1555 */
#ifndef PS1GPU_ATLAS2
#define PS1GPU_ATLAS2 0       /* a second, 1024x1024 atlas: 15 more slots (and its own white block) */
#endif
#ifndef PS1GPU_TEXWIN
#define PS1GPU_TEXWIN 1       /* atlas in 64x64 cells: a slot is a 64/128/256 window of a page, not the whole page */
#endif
#if PS1GPU_TEXWIN && PS1GPU_ATLAS2
#error PS1GPU_TEXWIN replaces PS1GPU_ATLAS2
#endif
#ifndef PS1GPU_FILLCPU
#define PS1GPU_FILLCPU 1      /* MBX tiles cover only what primitives draw; fills (and a clear) outside that are CPU fills */
#endif
#ifndef PS1GPU_WB32
#define PS1GPU_WB32 1         /* write-back stores two VRAM pixels at a time */
#endif
#ifndef PS1GPU_WB32_TR
#define PS1GPU_WB32_TR 1      /* transposed tiles: write-back takes two target rows (two VRAM columns) at a time, one 32-bit store each */
#endif
#ifndef PS1GPU_BG4X4
#define PS1GPU_BG4X4 1        /* background conversion writes Morton 4x4 blocks (32 bytes) in order, not scattered texels */
#endif
#ifndef PS1GPU_SPRWRAP
#define PS1GPU_SPRWRAP 1      /* a sprite whose UVs wrap at 256 is drawn as up to 4 pieces on the MBX, not by the CPU */
#endif
#ifndef PS1GPU_AUTO_WARM_DRAWS
#define PS1GPU_AUTO_WARM_DRAWS 2   /* auto: a probe's warm-up lasts this many drawing frames, not 2 vblanks (0: old rule) */
#endif
#ifndef PS1GPU_EMPTYAREA
#define PS1GPU_EMPTYAREA 1    /* primitives under an inverted (empty) draw area are dropped, as unai draws nothing (was: CPU) */
#endif
#ifndef PS1GPU_SUBAREA
#define PS1GPU_SUBAREA 1      /* a draw area inside the open scene's area keeps the scene: prims wholly outside it are dropped, lines and untextured-wrap sprites crossing it are cut to it, other crossing prims flush */
#endif
#ifndef PS1GPU_BGRECT
#define PS1GPU_BGRECT 1       /* the lazy background converts only the rect the MBX renders and writes back, not the whole area */
#endif
#ifndef PS1GPU_LINES
#define PS1GPU_LINES 1        /* lines and polylines are drawn on the MBX as 1-pixel-thick parallelograms, not by the CPU */
#endif
#ifndef PS1GPU_BIN
#define PS1GPU_BIN 1          /* a batch that crosses a tile edge sends that tile only its triangles that touch it */
#endif
#if PS1GPU_BIN && PS1GPU_ATLAS2
#error PS1GPU_BIN keeps its triangles where PS1GPU_ATLAS2 is
#endif
#define ATLAS2  ((uint16_t *)0x09c00000u)      /* PS1GPU_ATLAS2: 1024x1024 ARGB1555, 2 MB */
#define VRAMMEM 0x09800000u                     /* PS1 VRAM (CPU only), 2 MB + 4 KB */
#define VERTS   ((void *)0x09b00000u)           /* scene vertex store (CPU only), 1 MB; PS1GPU_BIN: 1 MB more after it */
/* nothing else uses 0x08a30000..0x0a000000: the kernel keeps its MBX pools in MM_DMA, gl2 only
   the texture arena handed to it, and egl_nano (0x09f00000) is never opened by this app */
#define VA(p)   ((uint32_t)(uintptr_t)(p) - MM_DRAM)

static gl2_ctx C;
static gl2_prog_obj progs[GL2_MAX_PROGRAMS];
static gl2_nano B;
static uint32_t segment[4096];
static const struct nanoos_api *api;
static uint32_t prog, alias;
static int loc_pos, loc_col, loc_uv, loc_a, loc_b;
static int on;            /* polygons go to the GPU (this frame) */
static int ready;         /* the GPU is open and has not faulted */
static int automode;      /* pick the renderer per frame by measured cost */
extern int gl2_nano_dbg[4];   /* gl2nano.c: [0] finish rc, [1] render_async rc */
static int queue_ok;      /* PS1GPU_QUEUE and the kernel queues one render (API 22+) */
static uint32_t rt;       /* render us this frame, either renderer */
static int timing;        /* inside a timed renderer call */
static int unai_stale;    /* unai's E1-E6 state is behind ex_regs */
static uint32_t st[PS1GPU_STATS];
static uint32_t *ex;      /* gpulib's ex_regs (E1..E6 at [1]..[6]) */

/* ---------- twiddle (Morton) tables: x at odd bits, y at even bits (gl2tex rect_morton) ---------- */
static uint32_t mxt[512], myt[512];
static uint32_t spread(uint32_t v) {
    v &= 0xffffu; v = (v | (v << 8)) & 0x00ff00ffu; v = (v | (v << 4)) & 0x0f0f0f0fu;
    v = (v | (v << 2)) & 0x33333333u; return (v | (v << 1)) & 0x55555555u;
}
static inline uint32_t slot_base(unsigned s) { return ((spread(s & 7u) << 1) | spread(s >> 3)) << 16; }

static void cache_clean(const void *p, uint32_t bytes) {
#if defined(__arm__)
    if (!alias) { __asm__ volatile("dsb sy" ::: "memory"); return; }
    for (uintptr_t l = (uintptr_t)p & ~31u; l < (uintptr_t)p + bytes; l += 32u) __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(l) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)p; (void)bytes;
#endif
}
static void cache_invalidate(const void *p, uint32_t bytes) {
#if defined(__arm__)
    if (!alias) return;
    for (uintptr_t l = (uintptr_t)p & ~31u; l < (uintptr_t)p + bytes; l += 32u) __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(l) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)p; (void)bytes;
#endif
}
#define CPU(p) ((void *)((uintptr_t)(p) + alias))

/* ---------- texture atlas ---------- */
enum { V_A, V_N, V_S, V_M };
#define NSLOT1 63         /* atlas 1 slots; its slot 63: white block for untextured primitives */
#define NSLOT (NSLOT1 + (PS1GPU_ATLAS2 ? 15 : 0))   /* atlas 2 (tex 3): slots 63..77, its slot 15 white */
#define WHITE2 ((3 * 256 + 16) * 2)                 /* atlas 2's white texel, in 1/2048 units */
static inline uint16_t *slot_ptr(unsigned s) {   /* CPU view of a slot's first texel */
    if (s < NSLOT1) return (uint16_t *)CPU(ATLAS) + slot_base(s);
    s -= NSLOT1; return (uint16_t *)CPU(ATLAS2) + (((spread(s & 3u) << 1) | spread(s >> 2)) << 16);
}
#if PS1GPU_TEXWIN
#define WHITE_U (31 * 64 + 16)   /* cell 1023 (atlas 1984..2047, 1984..2047) is white */
#define WHITE_V (31 * 64 + 16)
#else
#define WHITE_U (7 * 256 + 16)
#define WHITE_V (7 * 256 + 16)
#endif
typedef struct {
    uint32_t k1, k2;      /* k1: texpage bits 0-8 | variant << 9 | clut << 16; k2: texture window */
    uint64_t valid;       /* 32x32 blocks converted */
    uint32_t used;        /* scene serial of last use */
    int16_t x0, y0, x1, y1, cx0, cx1, cy; /* VRAM source (inclusive), CLUT row */
    uint8_t live, pal_ok;
    uint16_t pal[256];
} tex_t;
static tex_t tc[NSLOT];
static uint32_t serial;          /* scene serial */
static uint64_t scene_slots[2]; /* slots sampled by the open scene */
#define SS_HAS(i) ((scene_slots[(i) >> 6] >> ((i) & 63u)) & 1u)
#define SS_SET(i) (scene_slots[(i) >> 6] |= 1ull << ((i) & 63u))
#define SS_CLR() (scene_slots[0] = scene_slots[1] = 0)
static int last_slot = -1;
static unsigned cur_tex;          /* the open batch's texture: 0 atlas, 1/2 background, 3 atlas 2 */

static inline uint16_t conv(uint32_t p, unsigned var) {
    uint32_t rgb = ((p & 31u) << 10) | (p & 0x3e0u) | ((p >> 10) & 31u), stp = p >> 15;
    switch (var) {
    case V_A: return (uint16_t)(p ? rgb | 0x8000u : 0u);
    case V_N: return (uint16_t)(p && !stp ? rgb | 0x8000u : 0u);
    case V_S: return (uint16_t)(stp ? rgb | 0x8000u : 0u);
    default:  return (uint16_t)(stp ? 0xffffu : 0u);
    }
}
/* PS1GPU_BG_KEEP: each draw area's VRAM kept as a background texture, updated by the write-back,
   so a scene that starts from VRAM does not convert the area again. bk_*: area rect; dropped when
   anything else writes VRAM there. */
static struct { int x0, y0, x1, y1, live; uint32_t used; } bk[2];
static int bk_cur = -1;   /* the buffer this scene's background / write-back uses */
static uint32_t bk_serial;
static inline uint16_t *bk_tex(int i) { return i ? BGTEX2 : BGTEX; }
static struct { int x0, y0, x1, y1, live; uint32_t argb; } solid;   /* PS1GPU_FILL_CLEAR: the last CPU fill, while VRAM there is unchanged */
#if PS1GPU_TEXWIN
static void tw_invalidate(int x0, int y0, int x1, int y1);
#endif
static void tex_invalidate(int x0, int y0, int x1, int y1) {   /* inclusive VRAM rect */
    if (solid.live && !(x1 < solid.x0 || x0 > solid.x1 || y1 < solid.y0 || y0 > solid.y1)) solid.live = 0;
    for (unsigned i = 0; i < 2; ++i) if (bk[i].live && !(x1 < bk[i].x0 || x0 > bk[i].x1 || y1 < bk[i].y0 || y0 > bk[i].y1)) bk[i].live = 0;
#if PS1GPU_TEXWIN
    tw_invalidate(x0, y0, x1, y1); return;
#endif
    for (unsigned i = 0; i < NSLOT; ++i) {
        tex_t *t = &tc[i];
        if (!t->live) continue;
        int hit = !(x1 < t->x0 || x0 > t->x1 || y1 < t->y0 || y0 > t->y1);
        if (t->cx1 >= 0 && !(x1 < t->cx0 || x0 > t->cx1 || y1 < t->cy || y0 > t->cy)) hit = 1;
        if (hit) { t->valid = 0; t->pal_ok = 0; }
    }
}
static void convert_block(tex_t *t, unsigned slot, unsigned bx, unsigned by) {
    const uint16_t *vram = gpu.vram;
    const unsigned vp = vram_pitch();
    unsigned depth = (t->k1 >> 7) & 3u, tx = (t->k1 & 15u) * 64u, ty = ((t->k1 >> 4) & 1u) * 256u, var = (t->k1 >> 9) & 3u;
    unsigned wmx = (t->k2 & 31u) * 8u, wmy = ((t->k2 >> 5) & 31u) * 8u, wox = ((t->k2 >> 10) & 31u) * 8u, woy = ((t->k2 >> 15) & 31u) * 8u;
    if (depth == 3) depth = 2;
    if (depth < 2 && !t->pal_ok) {
        unsigned clut = t->k1 >> 16, cx = (clut & 63u) * 16u, cy = (clut >> 6) & 511u, n = depth ? 256u : 16u;
        for (unsigned i = 0; i < n; ++i) t->pal[i] = conv(vram[cy * vp + ((cx + i) & 1023u)], var);
        t->pal_ok = 1;
    }
    uint16_t *dst = slot_ptr(slot);
    for (unsigned v = by * 32u; v < by * 32u + 32u; ++v) {
        unsigned vv = (v & ~wmy) | (woy & wmy);
        const uint16_t *row = vram + ((ty + vv) & 511u) * vp;
        uint32_t my = myt[v];
        for (unsigned u = bx * 32u; u < bx * 32u + 32u; ++u) {
            unsigned uu = (u & ~wmx) | (wox & wmx);
            uint16_t p;
            if (depth == 0) p = t->pal[(row[(tx + (uu >> 2)) & 1023u] >> ((uu & 3u) * 4u)) & 15u];
            else if (depth == 1) p = t->pal[(row[(tx + (uu >> 1)) & 1023u] >> ((uu & 1u) * 8u)) & 255u];
            else p = conv(row[(tx + uu) & 1023u], var);
            dst[mxt[u] | my] = p;
        }
    }
    cache_clean(dst + (mxt[bx * 32u] | myt[by * 32u]), 2048u);
    ++st[5];
}

#if PS1GPU_TEXWIN
/* ---------- windowed atlas: 1024 cells of 64x64 texels (Morton order: a cell is 8 KB contiguous,
   an aligned run of 4 / 16 cells is a 128 / 256 square). A slot holds a window of a page (as seen
   through one CLUT, texture window and variant): 64x64 at a multiple of 32, 128x128 at a multiple
   of 64, or the whole 256x256 page, the smallest that holds the primitive's UVs. Slots are found
   through a hash, evicted by a clock over the cells; VRAM writes drop the blocks of the windows
   they touch (the window's VRAM rect, not the page's). Cell 1023 is white. ---------- */
#define TW_CELLS 1024u
#define TW_NT 1024u
#define TW_HASH 512u
typedef struct {
    uint32_t k1, k2, used;
    uint64_t valid;               /* 32x32 blocks of the window converted (index by * 8 + bx) */
    int16_t x0, y0, x1, y1, cx0, cx1, cy; /* VRAM rect the window reads, CLUT row (cx1 < 0: none) */
    int16_t bu, bv;               /* atlas texel of page texel (0, 0): cell origin - window origin */
    uint16_t m, next;             /* first cell (Morton); hash chain (0xffff: end) */
    uint8_t wu, wv, sz, live;     /* window origin (texels), size 64 << sz */
} twe_t;
static twe_t twe[TW_NT];
static int16_t tw_owner[TW_CELLS];   /* entry in the cell, -1 free, -2 white */
static uint16_t tw_head[TW_HASH], tw_free[TW_NT], tw_nfree;
static unsigned tw_hand[3], tw_cfree;   /* clock hand per size, free cells */
static int tw_last = -1;
static inline unsigned unspread(uint32_t v) {
    v &= 0x55555555u; v = (v | (v >> 1)) & 0x33333333u; v = (v | (v >> 2)) & 0x0f0f0f0fu;
    v = (v | (v >> 4)) & 0x00ff00ffu; return (v | (v >> 8)) & 0xffffu;
}
static inline unsigned tw_hash(uint32_t k1, uint32_t k2, unsigned wu, unsigned wv, unsigned sz) {
    return ((k1 * 0x9e3779b1u) ^ (k2 * 0x85ebca6bu) ^ ((wu | wv << 8 | sz << 16) * 0xc2b2ae35u)) >> 23;
}
static void tw_reset(void) {
    for (unsigned i = 0; i < TW_CELLS; ++i) tw_owner[i] = -1;
    tw_owner[TW_CELLS - 1u] = -2;
    for (unsigned i = 0; i < TW_HASH; ++i) tw_head[i] = 0xffffu;
    for (unsigned i = 0; i < TW_NT; ++i) { twe[i].live = 0; tw_free[i] = (uint16_t)(TW_NT - 1u - i); }
    tw_nfree = TW_NT; tw_last = -1; tw_hand[0] = tw_hand[1] = tw_hand[2] = 0; tw_cfree = TW_CELLS - 1u;
}
static void tw_evict(unsigned e) {
    twe_t *t = &twe[e];
    unsigned h = tw_hash(t->k1, t->k2, t->wu, t->wv, t->sz);
    uint16_t *pp = &tw_head[h];
    while (*pp != e) pp = &twe[*pp].next;
    *pp = t->next;
    for (unsigned i = 0, n = 1u << (2u * t->sz); i < n; ++i) tw_owner[t->m + i] = -1;
    tw_cfree += 1u << (2u * t->sz);
    t->live = 0; tw_free[tw_nfree++] = (uint16_t)e;
    if (tw_last == (int)e) tw_last = -1;
    ++st[11];
}
static void tw_invalidate(int x0, int y0, int x1, int y1) {
    for (unsigned i = 0; i < TW_NT; ++i) {
        twe_t *t = &twe[i];
        if (!t->live || !t->valid) continue;
        int hit = !(x1 < t->x0 || x0 > t->x1 || y1 < t->y0 || y0 > t->y1);
        if (t->cx1 >= 0 && !(x1 < t->cx0 || x0 > t->cx1 || y1 < t->cy || y0 > t->cy)) hit = 1;
        if (hit) t->valid = 0;
    }
}
/* run of n cells (aligned) for a new window: a free one, else the clock's next run that this scene
   does not sample (the hand moves on, so windows found since survive a round) */
static int tw_alloc(unsigned sz) {
    unsigned n = 1u << (2u * sz), runs = TW_CELLS / n;
    if (tw_cfree >= n)
        for (unsigned k = 0; k < runs; ++k) {
            unsigned r = (tw_hand[sz] + k) % runs, m = r * n, i = 0;
            while (i < n && tw_owner[m + i] == -1) ++i;
            if (i == n) { tw_hand[sz] = (r + 1u) % runs; return (int)m; }
        }
    for (unsigned k = 0; k < runs; ++k) {
        unsigned r = (tw_hand[sz] + k) % runs, m = r * n, ok = 1;
        for (unsigned i = 0; i < n && ok; ++i) { int o = tw_owner[m + i]; if (o == -2 || (o >= 0 && twe[o].used == serial)) ok = 0; }
        if (!ok) continue;
        for (unsigned i = 0; i < n; ++i) { int o = tw_owner[m + i]; if (o >= 0) tw_evict((unsigned)o); }
        tw_hand[sz] = (r + 1u) % runs;
        return (int)m;
    }
    return -1;
}
/* texels u..u+3 of page row `row` (no texture window), converted */
static inline void tw_quad(uint16_t *o, const uint16_t *row, unsigned tx, unsigned depth, unsigned u, unsigned var, const uint16_t *pal) {
    if (depth == 0) { uint32_t w = row[(tx + (u >> 2)) & 1023u]; o[0] = pal[w & 15u]; o[1] = pal[(w >> 4) & 15u]; o[2] = pal[(w >> 8) & 15u]; o[3] = pal[w >> 12]; }
    else if (depth == 1) { uint32_t a = row[(tx + (u >> 1)) & 1023u], b = row[(tx + (u >> 1) + 1u) & 1023u]; o[0] = pal[a & 255u]; o[1] = pal[a >> 8]; o[2] = pal[b & 255u]; o[3] = pal[b >> 8]; }
    else for (unsigned i = 0; i < 4; ++i) o[i] = conv(row[(tx + u + i) & 1023u], var);
}
static inline uint16_t tw_texel(const uint16_t *row, unsigned tx, unsigned depth, unsigned uu, unsigned var, const uint16_t *pal) {
    if (depth == 0) return pal[(row[(tx + (uu >> 2)) & 1023u] >> ((uu & 3u) * 4u)) & 15u];
    if (depth == 1) return pal[(row[(tx + (uu >> 1)) & 1023u] >> ((uu & 1u) * 8u)) & 255u];
    return conv(row[(tx + uu) & 1023u], var);
}
/* one 32x32 block of a window, written in Morton order: 4x4 texels (32 bytes) at a time */
static void tw_block(const twe_t *t, unsigned bx, unsigned by, const uint16_t *pal) {
    const uint16_t *vram = gpu.vram;
    const unsigned vp = vram_pitch();
    unsigned depth = (t->k1 >> 7) & 3u, tx = (t->k1 & 15u) * 64u, ty = ((t->k1 >> 4) & 1u) * 256u, var = (t->k1 >> 9) & 3u;
    unsigned wmx = (t->k2 & 31u) * 8u, wmy = ((t->k2 >> 5) & 31u) * 8u, wox = ((t->k2 >> 10) & 31u) * 8u, woy = ((t->k2 >> 15) & 31u) * 8u;
    if (depth == 3) depth = 2;
    uint16_t *base = (uint16_t *)CPU(ATLAS) + ((uint32_t)t->m << 12);
    for (unsigned qy = 0; qy < 32u; qy += 4u)
        for (unsigned qx = 0; qx < 32u; qx += 4u) {
            unsigned lx = bx * 32u + qx, ly = by * 32u + qy;   /* window texel of the 4x4 */
            uint16_t p[4][4];
            for (unsigned j = 0; j < 4u; ++j) {
                unsigned v = t->wv + ly + j, vv = (v & ~wmy) | (woy & wmy);
                const uint16_t *row = vram + ((ty + vv) & 511u) * vp;
                unsigned u = t->wu + lx;
                if (!wmx) tw_quad(p[j], row, tx, depth, u, var, pal);
                else for (unsigned i = 0; i < 4u; ++i) { unsigned uu = ((u + i) & ~wmx) | (wox & wmx); p[j][i] = tw_texel(row, tx, depth, uu, var, pal); }
            }
            uint32_t *d = (uint32_t *)(base + (mxt[lx] | myt[ly]));   /* Morton 4x4: (0,0)(0,1)(1,0)(1,1) (0,2)(0,3)(1,2)(1,3) ... */
            d[0] = p[0][0] | (uint32_t)p[1][0] << 16; d[1] = p[0][1] | (uint32_t)p[1][1] << 16;
            d[2] = p[2][0] | (uint32_t)p[3][0] << 16; d[3] = p[2][1] | (uint32_t)p[3][1] << 16;
            d[4] = p[0][2] | (uint32_t)p[1][2] << 16; d[5] = p[0][3] | (uint32_t)p[1][3] << 16;
            d[6] = p[2][2] | (uint32_t)p[3][2] << 16; d[7] = p[2][3] | (uint32_t)p[3][3] << 16;
        }
    cache_clean(base + (mxt[bx * 32u] | myt[by * 32u]), 2048u);
    ++st[5];
}
static int tw_get(uint32_t k1, uint32_t k2, unsigned u0, unsigned u1, unsigned v0, unsigned v1) {
    unsigned sz = 0, wu = 0, wv = 0;
    for (;; ++sz) {   /* the smallest window holding u0..u1 x v0..v1 */
        unsigned S = 64u << sz, h = S >> 1;
        if (sz == 2u) { wu = wv = 0; break; }
        wu = u0 / h * h; if (wu > 256u - S) wu = 256u - S;
        wv = v0 / h * h; if (wv > 256u - S) wv = 256u - S;
        if (u1 < wu + S && v1 < wv + S) break;
    }
    int s = -1;
    if (tw_last >= 0) { const twe_t *t = &twe[tw_last]; if (t->k1 == k1 && t->k2 == k2 && t->wu == wu && t->wv == wv && t->sz == sz) s = tw_last; }
    unsigned h = tw_hash(k1, k2, wu, wv, sz);
    if (s < 0) for (unsigned e = tw_head[h]; e != 0xffffu; e = twe[e].next) { const twe_t *t = &twe[e]; if (t->k1 == k1 && t->k2 == k2 && t->wu == wu && t->wv == wv && t->sz == sz) { s = (int)e; break; } }
    if (s < 0) {
        int m = tw_alloc(sz);   /* entries >= cells - 1: an entry is always free */
        if (m < 0 || !tw_nfree) return -1;
        s = tw_free[--tw_nfree];
        twe_t *t = &twe[s];
        unsigned S = 64u << sz, depth = (k1 >> 7) & 3u, tx = (k1 & 15u) * 64u, ty = ((k1 >> 4) & 1u) * 256u;
        if (depth == 3) depth = 2;
        unsigned sh = depth == 0 ? 2u : depth == 1 ? 1u : 0u;
        t->k1 = k1; t->k2 = k2; t->wu = (uint8_t)wu; t->wv = (uint8_t)wv; t->sz = (uint8_t)sz; t->m = (uint16_t)m; t->valid = 0; t->live = 1;
        unsigned cx = unspread((uint32_t)m << 12 >> 1) / 64u, cy = unspread((uint32_t)m << 12) / 64u;   /* cell origin in 64s */
        t->bu = (int16_t)((int)(cx * 64u) - (int)wu); t->bv = (int16_t)((int)(cy * 64u) - (int)wv);
        if (k2 & 0x3ffu) { t->x0 = (int16_t)tx; t->x1 = (int16_t)(tx + (256u >> sh) - 1u); t->y0 = (int16_t)ty; t->y1 = (int16_t)(ty + 255u); }   /* texture window: the page */
        else { t->x0 = (int16_t)(tx + (wu >> sh)); t->x1 = (int16_t)(tx + ((wu + S - 1u) >> sh)); t->y0 = (int16_t)(ty + wv); t->y1 = (int16_t)(ty + wv + S - 1u); }
        if (t->x1 > 1023) { t->x0 = 0; t->x1 = 1023; }   /* wraps to column 0: the whole row band */
        if (depth < 2) { unsigned clut = k1 >> 16; t->cx0 = (int16_t)((clut & 63u) * 16u); t->cx1 = (int16_t)(t->cx0 + (depth ? 255 : 15)); t->cy = (int16_t)((clut >> 6) & 511u); if (t->cx1 > 1023) { t->cx0 = 0; t->cx1 = 1023; } }
        else { t->cx0 = 0; t->cx1 = -1; t->cy = 0; }
        for (unsigned i = 0, n = 1u << (2u * sz); i < n; ++i) tw_owner[m + i] = (int16_t)s;
        tw_cfree -= 1u << (2u * sz);
        t->next = tw_head[h]; tw_head[h] = (uint16_t)s;
    }
    twe_t *t = &twe[s];
    uint64_t need = 0;
    for (unsigned by = (v0 - t->wv) >> 5; by <= ((v1 - t->wv) >> 5); ++by) for (unsigned bx = (u0 - t->wu) >> 5; bx <= ((u1 - t->wu) >> 5); ++bx) need |= 1ull << (by * 8u + bx);
    if (need & ~t->valid) {
        uint32_t t0 = api->usec();
        static uint16_t pal[256];
        unsigned depth = (k1 >> 7) & 3u, var = (k1 >> 9) & 3u;
        if (depth < 2) {
            const unsigned vp = vram_pitch(), clut = k1 >> 16, cx = (clut & 63u) * 16u, cy = (clut >> 6) & 511u, n = depth ? 256u : 16u;
            const uint16_t *cr = gpu.vram + cy * vp;
            for (unsigned i = 0; i < n; ++i) pal[i] = conv(cr[(cx + i) & 1023u], var);
        }
        for (unsigned i = 0; i < 64; ++i) if ((need >> i) & ~(t->valid >> i) & 1u) tw_block(t, i & 7u, i >> 3, pal);
        t->valid |= need;
        st[9] += api->usec() - t0;
    }
    t->used = serial; tw_last = s;
    return s;
}
#endif
static void scene_flush(void);
/* slot for key, blocks covering u0..u1 x v0..v1 (0..255) converted; -1: none free */
static int tex_get(uint32_t k1, uint32_t k2, unsigned u0, unsigned u1, unsigned v0, unsigned v1) {
#if PS1GPU_TEXWIN
    return tw_get(k1, k2, u0, u1, v0, v1);
#endif
    int s = -1;
    if (last_slot >= 0 && tc[last_slot].live && tc[last_slot].k1 == k1 && tc[last_slot].k2 == k2) s = last_slot;
    else {
        for (unsigned i = 0; i < NSLOT; ++i) if (tc[i].live && tc[i].k1 == k1 && tc[i].k2 == k2) { s = (int)i; break; }
        if (s < 0) {
            uint32_t best = 0xffffffffu;
            int pref = PS1GPU_ATLAS2 && cur_tex == 3, fs = -1;   /* atlas 2: a free slot in the atlas being drawn from, so batches don't split */
            for (unsigned i = 0; i < NSLOT; ++i) {
                if (!tc[i].live) { if (fs < 0 || (pref && (unsigned)fs < NSLOT1 && i >= NSLOT1)) fs = (int)i; if (!pref || i >= NSLOT1) break; continue; }
                if (SS_HAS(i)) continue;
                if (tc[i].used < best || (tc[i].used == best && pref && i >= NSLOT1)) { best = tc[i].used; s = (int)i; }
            }
            if (fs >= 0) s = fs;
            if (s < 0) return -1;
            if (tc[s].live) ++st[11];
            tex_t *t = &tc[s];
            unsigned depth = (k1 >> 7) & 3u, tx = (k1 & 15u) * 64u, ty = ((k1 >> 4) & 1u) * 256u;
            unsigned wide = depth == 0 ? 64u : depth == 1 ? 128u : 256u;
            t->k1 = k1; t->k2 = k2; t->valid = 0; t->pal_ok = 0; t->live = 1;
            t->x0 = (int16_t)tx; t->x1 = (int16_t)(tx + wide - 1u); t->y0 = (int16_t)ty; t->y1 = (int16_t)(ty + 255u);
            if (t->x1 > 1023) t->x1 = 1023;   /* a page at the right edge wraps: invalidate conservatively */
            if (depth < 2) { unsigned clut = k1 >> 16; t->cx0 = (int16_t)((clut & 63u) * 16u); t->cx1 = (int16_t)(t->cx0 + (depth ? 255 : 15)); t->cy = (int16_t)((clut >> 6) & 511u); if (t->cx1 > 1023) t->cx1 = 1023; }
            else { t->cx0 = 0; t->cx1 = -1; t->cy = 0; }
        }
    }
    tex_t *t = &tc[s];
    uint64_t need = 0;
    for (unsigned by = v0 >> 5; by <= (v1 >> 5); ++by) for (unsigned bx = u0 >> 5; bx <= (u1 >> 5); ++bx) need |= 1ull << (by * 8u + bx);
    if (need & ~t->valid) {
        uint32_t t0 = api->usec();
        for (unsigned i = 0; i < 64; ++i) if ((need >> i) & ~(t->valid >> i) & 1u) convert_block(t, (unsigned)s, i & 7u, i >> 3);
        t->valid |= need;
        st[9] += api->usec() - t0;
    }
    t->used = serial; SS_SET((unsigned)s); last_slot = s;
    return s;
}

/* ---------- scene: vertices and batches recorded, rendered at flush (in tiles when wide) ---------- */
typedef struct { int16_t x, y, z, w; uint8_t r, g, b, a; int16_t u, v; } vtx_t;
#define VCAP 65536u                       /* 1 MB at VERTS (cached alias) */
#define BCAP 4096u
#define BATCH_MAX 255u                    /* vertices per draw call (multiple of 3) */
enum { BL_ALPHA, BL_ADD, BL_INVERT };
typedef struct { uint8_t blend, tex; uint16_t count; uint32_t first; int16_t x0, y0, x1, y1; } batch_t;   /* bbox: area coords */
static vtx_t *vs;                         /* vertex store */
static batch_t bt[BCAP];
static unsigned vn, nb;
static int scene;                         /* a scene is open */
static int sub_on, sb_x0, sb_y0, sb_x1, sb_y1;   /* PS1GPU_SUBAREA: the draw area now, inside the scene's (ax*) and smaller */
static uint32_t clear_argb;
static uint16_t clear_vram;               /* the clear colour as a VRAM pixel */
static int ax0, ay0, ax1, ay1;            /* its draw area (inclusive) */
static int bg_pending;                    /* PS1GPU_LAZY_BG: batch 0 samples the area's VRAM, not converted yet */
static int cv_x0, cv_y0, cv_x1, cv_y1;    /* PS1GPU_LAZY_BG: a rect covered by opaque fills, cv_x0 > cv_x1: none */
static int dx0, dy0, dx1, dy1;            /* drawn bbox (inclusive), dx0 > dx1: none */
static int px0, py0, px1, py1;            /* PS1GPU_FILLCPU: what primitives drew (inclusive), px0 > px1: none */
#define NFL 8u
static struct { int16_t x0, y0, x1, y1; uint16_t c; } fl[NFL];   /* PS1GPU_FILLCPU: the scene's fills in order (VRAM colour); a clear is the first */
static unsigned nfl;

static inline vtx_t *reserve(unsigned n, unsigned blend) {   /* room checked by the caller (room()) */
    batch_t *k = nb ? &bt[nb - 1] : 0;
    if (!k || k->blend != blend || k->tex != cur_tex || k->count + n > BATCH_MAX) {
        k = &bt[nb++]; k->blend = (uint8_t)blend; k->tex = (uint8_t)cur_tex; k->count = 0; k->first = vn;
        k->x0 = k->y0 = 32767; k->x1 = k->y1 = -32768;
    }
    k->count = (uint16_t)(k->count + n);
    vtx_t *o = &vs[vn]; vn += n;
    return o;
}
static inline void note(const vtx_t *o, unsigned n) {   /* grow the open batch's bbox */
    batch_t *k = &bt[nb - 1];
    for (unsigned i = 0; i < n; ++i) {
        if (o[i].x < k->x0) k->x0 = o[i].x; if (o[i].x > k->x1) k->x1 = o[i].x;
        if (o[i].y < k->y0) k->y0 = o[i].y; if (o[i].y > k->y1) k->y1 = o[i].y;
    }
}
static inline int room(void) { return vn + 96u <= VCAP && nb + 24u <= BCAP; }
static inline int16_t uvq(unsigned t) { t *= 16u; return (int16_t)(t > 32767u ? 32767u : t); }

static void area_of_regs(int *x0, int *y0, int *x1, int *y1) {
    *x0 = (int)(ex[3] & 0x3ffu); *y0 = (int)((ex[3] >> 10) & 0x1ffu);
    *x1 = (int)(ex[4] & 0x3ffu); *y1 = (int)((ex[4] >> 10) & 0x1ffu);
}
static int area_ok(void) {   /* up to 512x512 (background texture); rendered in tiles of <= 240x432 */
    int x0, y0, x1, y1; area_of_regs(&x0, &y0, &x1, &y1);
    return x1 >= x0 && y1 >= y0 && x1 - x0 < 512 && y1 - y0 < 512;
}
/* PS1GPU_SUBAREA: may a primitive covering pixels [x0, x1) x [y0, y1) go into the open scene? If it may cross
   the edge of a smaller draw area set inside it, the scene is flushed: the next one has that area as its own.
   Returns -1 for a primitive wholly outside the smaller area: unai would draw nothing, so it is dropped. */
static int sub_check(int x0, int y0, int x1, int y1) {
    if (!scene || !sub_on) return 0;
    if (x0 >= sb_x0 && y0 >= sb_y0 && x1 - 1 <= sb_x1 && y1 - 1 <= sb_y1) return 0;
    if (x1 < sb_x0 || y1 < sb_y0 || x0 > sb_x1 || y0 > sb_y1) return -1;
    ++st[63]; scene_flush();
    return !on;
}
static void gpu_fault(int rc) {
    st[13] = (uint32_t)rc; ++st[10];
    if (B.fault) gl2_nano_recover(&B);
    scene = 0; vn = nb = 0; SS_CLR();
    on = 0; ready = 0; unai_stale = 1;   /* unai from now on */
    bk[0].live = bk[1].live = 0; solid.live = 0;
}
static void push_quad_raw(int r0, int c0, int r1, int c1, int u0, int v0, int u1, int v1, uint8_t r, uint8_t g, uint8_t b, uint8_t a, unsigned blend);
#define BG_PX(p) (0x8000u | (((p) & 31u) << 10) | ((p) & 0x3e0u) | (((p) >> 10) & 31u))
/* the area's VRAM as a Morton texture (texel (x, y) = VRAM (ax0 + x, ay0 + y)), for x in [xs, xe), y in [ys, ye) */
static void bg_convert_rect(uint16_t *bg, int xs, int ys, int xe, int ye) {
    const uint16_t *vram = gpu.vram;
    const int vp = (int)vram_pitch();
    xs &= ~3; ys &= ~3;   /* Morton 4x4 blocks start at multiples of 4 */
    int w4 = xs, h4 = ys;   /* the blocks cover [xs, w4) x [ys, h4) */
    if (PS1GPU_BG4X4 && ax0 + xe <= 1024) {   /* 4x4 blocks: Morton (0,0)(0,1)(1,0)(1,1) (0,2)(0,3)(1,2)(1,3) ..., x on the odd bits */
        w4 = xs + ((xe - xs) & ~3); h4 = ys + ((ye - ys) & ~3);
        for (int y = ys; y < h4; y += 4) {
            const uint16_t *r0 = vram + (ay0 + y) * vp + ax0, *r1 = r0 + vp, *r2 = r1 + vp, *r3 = r2 + vp;
            uint32_t my = myt[y];
            for (int x = xs; x < w4; x += 4) {
                uint32_t *d = (uint32_t *)(bg + (mxt[x] | my));
                d[0] = BG_PX(r0[x]) | BG_PX(r1[x]) << 16;         d[1] = BG_PX(r0[x + 1]) | BG_PX(r1[x + 1]) << 16;
                d[2] = BG_PX(r2[x]) | BG_PX(r3[x]) << 16;         d[3] = BG_PX(r2[x + 1]) | BG_PX(r3[x + 1]) << 16;
                d[4] = BG_PX(r0[x + 2]) | BG_PX(r1[x + 2]) << 16; d[5] = BG_PX(r0[x + 3]) | BG_PX(r1[x + 3]) << 16;
                d[6] = BG_PX(r2[x + 2]) | BG_PX(r3[x + 2]) << 16; d[7] = BG_PX(r2[x + 3]) | BG_PX(r3[x + 3]) << 16;
            }
        }
    }
    for (int y = ys; y < ye; ++y) {   /* what the blocks left: the right columns, the bottom rows */
        const uint16_t *row = vram + (ay0 + y) * vp;
        uint32_t my = myt[y];
        for (int x = y < h4 ? w4 : xs; x < xe; ++x) {
            uint32_t p = row[(ax0 + x) & 1023];
            bg[mxt[x] | my] = (uint16_t)BG_PX(p);
        }
    }
    st[62] += (uint32_t)((xe - xs) * (ye - ys));
    /* Morton order: (xs, ys) is the first texel written, (xe-1, ye-1) the last */
    uint32_t m0 = mxt[xs] | myt[ys];
    cache_clean(bg + m0, ((mxt[xe - 1] | myt[ye - 1]) + 1u - m0) * 2u);
}
static void bg_convert(uint16_t *bg) { bg_convert_rect(bg, 0, 0, ax1 - ax0 + 1, ay1 - ay0 + 1); }
static void bg_upload(void) {   /* PS1GPU_LAZY_BG: the area's VRAM into BGTEX (batch 0 draws it) */
    uint32_t t0 = api->usec();
    /* PS1GPU_BGRECT: only under what the MBX renders and writes back (dx*); texels outside it are never written back */
    if (PS1GPU_BGRECT) bg_convert_rect(CPU(BGTEX), dx0 - ax0, dy0 - ay0, dx1 - ax0 + 1, dy1 - ay0 + 1);
    else bg_convert(CPU(BGTEX));
    ++st[3]; st[8] += api->usec() - t0;
}
static void cover(int x0, int y0, int x1, int y1) {   /* PS1GPU_LAZY_BG: an opaque fill; keep one covered rect */
    if (cv_x0 > cv_x1 || (x0 <= cv_x0 && y0 <= cv_y0 && x1 >= cv_x1 && y1 >= cv_y1)) { cv_x0 = x0; cv_y0 = y0; cv_x1 = x1; cv_y1 = y1; return; }
    if (x0 == cv_x0 && x1 == cv_x1 && y0 <= cv_y1 + 1 && y1 >= cv_y0 - 1) { if (y0 < cv_y0) cv_y0 = y0; if (y1 > cv_y1) cv_y1 = y1; return; }
    if (y0 == cv_y0 && y1 == cv_y1 && x0 <= cv_x1 + 1 && x1 >= cv_x0 - 1) { if (x0 < cv_x0) cv_x0 = x0; if (x1 > cv_x1) cv_x1 = x1; return; }
    if ((x1 - x0 + 1) * (y1 - y0 + 1) > (cv_x1 - cv_x0 + 1) * (cv_y1 - cv_y0 + 1)) { cv_x0 = x0; cv_y0 = y0; cv_x1 = x1; cv_y1 = y1; }
}
static int scene_open2(int clear, uint32_t argb);
static int scene_open(int clear, uint32_t argb) {   /* st[69]: its time but background conversion (st[8]) */
    uint32_t t0 = api->usec(), b0 = st[8];
    int rc = scene_open2(clear, argb);
    st[69] += api->usec() - t0 - (st[8] - b0);
    return rc;
}
static int scene_open2(int clear, uint32_t argb) {
    area_of_regs(&ax0, &ay0, &ax1, &ay1);
    scene = 1; sub_on = 0; ++serial; ++st[2]; dx0 = 1; dx1 = 0; dy0 = 1; dy1 = 0; bg_pending = 0; px0 = 1; px1 = 0; py0 = 1; py1 = 0; nfl = 0;
    vn = nb = 0; clear_argb = clear ? argb : 0xff000000u;
    clear_vram = (uint16_t)(((argb >> 19) & 31u) | ((argb >> 6) & 0x3e0u) | ((argb << 7) & 0x7c00u));
    if (PS1GPU_FILL_CLEAR && !clear && solid.live && solid.x0 <= ax0 && solid.y0 <= ay0 && solid.x1 >= ax1 && solid.y1 >= ay1) {
        clear = 1; argb = solid.argb; clear_argb = argb; ++st[48];   /* VRAM there is one colour: a clear, exactly */
        clear_vram = (uint16_t)(((argb >> 19) & 31u) | ((argb >> 6) & 0x3e0u) | ((argb << 7) & 0x7c00u));
    }
    bk_cur = -1;
    if (PS1GPU_BG_KEEP) {   /* the buffer kept for this area, else the older one */
        for (int i = 0; i < 2; ++i) if (bk[i].live && bk[i].x0 == ax0 && bk[i].y0 == ay0 && bk[i].x1 == ax1 && bk[i].y1 == ay1) bk_cur = i;
        if (bk_cur >= 0) bk[bk_cur].used = ++bk_serial;
    }
    if (!clear && PS1GPU_BG_KEEP && bk_cur >= 0) {   /* the kept copy is VRAM's: no conversion */
        int w = ax1 - ax0 + 1, h = ay1 - ay0 + 1;
        cur_tex = 1 + bk_cur; ++st[47];
        push_quad_raw(0, 0, w, h, 0, 0, w * 4, h * 4, 128, 128, 128, 128, BL_ALPHA);
    } else if (!clear && PS1GPU_LAZY_BG && !PS1GPU_BG_KEEP) {   /* the quad now, the texture at the flush (bg_upload) */
        int w = ax1 - ax0 + 1, h = ay1 - ay0 + 1;
        cur_tex = 1; bg_pending = 1; cv_x0 = 1; cv_x1 = 0;
        push_quad_raw(0, 0, w, h, 0, 0, w * 4, h * 4, 128, 128, 128, 128, BL_ALPHA);
    } else if (!clear) {   /* start from what VRAM holds: the area as a 512x512 texture, one opaque quad */
        uint32_t t0 = api->usec();
        if (PS1GPU_BG_KEEP) { bk_cur = bk[0].used <= bk[1].used ? 0 : 1; bk[bk_cur].x0 = ax0; bk[bk_cur].y0 = ay0; bk[bk_cur].x1 = ax1; bk[bk_cur].y1 = ay1; bk[bk_cur].live = 1; bk[bk_cur].used = ++bk_serial; }
        int w = ax1 - ax0 + 1, h = ay1 - ay0 + 1;
        bg_convert(CPU(bk_cur > 0 ? BGTEX2 : BGTEX));
        cur_tex = 1 + (bk_cur > 0);
        /* bg texel (x, y) = VRAM (ax0 + x, ay0 + y); push_quad_raw UVs are in 1/2048 units: x * 4 */
        push_quad_raw(0, 0, w, h, 0, 0, w * 4, h * 4, 128, 128, 128, 128, BL_ALPHA);
        ++st[3]; st[8] += api->usec() - t0;
    }
    if (clear) { fl[0].x0 = (int16_t)ax0; fl[0].y0 = (int16_t)ay0; fl[0].x1 = (int16_t)ax1; fl[0].y1 = (int16_t)ay1; fl[0].c = clear_vram; nfl = 1; }
    cur_tex = 0;
    return 0;
}
/* render one tile and write the drawn part back. tr: transposed (target rows = PS1 x, columns = PS1 y),
   else rows = PS1 y, columns = PS1 x. r0/c0: first row/column in area coords, th x tw: tile size */
#ifndef PS1GPU_CLIENT_ASYNC
#define PS1GPU_CLIENT_ASYNC 0   /* set by the Makefile (PS1_CLIENT_ASYNC): the GL runtime queues triangle vertex words to the kernel's DMA FIFO feeder */
#endif
#if PS1GPU_CLIENT_ASYNC
extern uint32_t gl2_client_async_stats[3], gl2_client_async_on;   /* gl2api.c: draws queued, words queued, ring syncs; on */
#endif
#ifndef PS1GPU_FUSED
#define PS1GPU_FUSED PS1GPU_CLIENT_ASYNC   /* triangles go to gl2 as index lists that start with a zero-area triangle: gl2 takes its
                                              fused short->native vertex path (and with PS1GPU_CLIENT_ASYNC queues the words to the DMA
                                              FIFO feeder) instead of gathering sequential arrays into floats; 0 = glDrawArrays */
#endif
#if PS1GPU_FUSED
#define FX_N 252u   /* triangle vertices per gl2 call; + the zero-area triangle = 255 (gl2 draws up to 256 in one gather) */
static uint16_t fx_idx[FX_N + 3u];   /* 0,0,0, 0,1,2,..: not sequential, so gl2 does not take its sequential-array path */
static void draw_tris(unsigned first, unsigned count) {
    if (!fx_idx[4]) for (unsigned i = 0; i < FX_N; ++i) fx_idx[3u + i] = (uint16_t)i;
    for (unsigned o = 0; o < count; o += FX_N) {
        unsigned n = count - o < FX_N ? count - o : FX_N;
        const vtx_t *v = &vs[first + o];
        glVertexAttribPointer(&C, 0, 4, GL_SHORT, 0, sizeof(vtx_t), &v->x);
        glVertexAttribPointer(&C, 1, 4, GL_UNSIGNED_BYTE, 1, sizeof(vtx_t), &v->r);
        glVertexAttribPointer(&C, 2, 2, GL_SHORT, 1, sizeof(vtx_t), &v->u);
        glDrawElements(&C, GL_TRIANGLES, (int)(n + 3u), GL_UNSIGNED_SHORT, fx_idx);
    }
}
#define DRAW_TRIS(first, count) draw_tris((unsigned)(first), (unsigned)(count))
#else
#define DRAW_TRIS(first, count) glDrawArrays(&C, GL_TRIANGLES, (int)(first), (int)(count))
#endif
static int tile_draw(int tr, unsigned r0, unsigned c0, unsigned th, unsigned tw, uint32_t *target) {
    uint32_t t0 = api->usec();
    float sx = 2.0f / (float)tw, sy = -2.0f / (float)th;
    glViewport(&C, 0, 432 - (int)th, (int)tw, (int)th);   /* gl2 places the window as 240x432: the target's top rows */
    if (tr) glUniform4f(&C, loc_a, 0.0f, sx, sy, 0.0f); else glUniform4f(&C, loc_a, sx, 0.0f, 0.0f, sy);
    glUniform4f(&C, loc_b, -1.0f - sx * (float)c0, 1.0f - sy * (float)r0, 0.0f, 0.0f);
    st[22] = (uint32_t)tr << 31 | r0 << 20 | c0 << 10 | (th >> 4) << 5 | (tw >> 4);
    int rc = gl2_nano_begin_target(&B, target, tw, th, tw, clear_argb);
    if (rc) { st[23] = 0xb0000000u | (uint32_t)(rc & 0xff); return rc; }
    /* the tile in area coords (x: PS1 x - ax0, y: PS1 y - ay0) */
    int tx0 = (int)(tr ? r0 : c0), ty0 = (int)(tr ? c0 : r0), tx1 = tx0 + (int)(tr ? th : tw) - 1, ty1 = ty0 + (int)(tr ? tw : th) - 1;
    unsigned blend = 99, tex = 99, bin_n = 0;   /* PS1GPU_BIN: vertices copied to vs[VCAP..] (gl2 reads them in glDrawArrays) */
    for (unsigned i = 0; i < nb; ++i) {
        const batch_t *k = &bt[i];
        if (!k->count || k->x1 < tx0 || k->x0 > tx1 + 1 || k->y1 < ty0 || k->y0 > ty1 + 1) continue;   /* empty, or not in this tile */
        if (k->blend != blend) {
            blend = k->blend;
            if (blend == BL_ALPHA) glBlendFunc(&C, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            else if (blend == BL_ADD) glBlendFunc(&C, GL_SRC_ALPHA, GL_ONE);
            else glBlendFunc(&C, GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
        }
        if (k->tex != tex) {
            tex = k->tex;
            if (tex == 3) gl2_bind_texture_native(&C, 0, VA(ATLAS2), 10u, GL2_TEX_ARGB1555);
            else if (tex) gl2_bind_texture_native(&C, 0, VA(tex == 2 ? BGTEX2 : BGTEX), 9u, GL2_TEX_ARGB1555);
            else gl2_bind_texture_native(&C, 0, VA(ATLAS), 11u, GL2_TEX_ARGB1555);
        }
        if (PS1GPU_BIN && (k->x0 < tx0 || k->x1 > tx1 + 1 || k->y0 < ty0 || k->y1 > ty1 + 1)) {   /* crosses the tile: its triangles that touch it */
            const vtx_t *v = &vs[k->first]; vtx_t *o = &vs[VCAP + bin_n];
            unsigned m = 0;
            for (unsigned i = 0; i < k->count; i += 3, v += 3) {
                int x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
                if (v[1].x < x0) x0 = v[1].x; if (v[1].x > x1) x1 = v[1].x; if (v[2].x < x0) x0 = v[2].x; if (v[2].x > x1) x1 = v[2].x;
                if (v[1].y < y0) y0 = v[1].y; if (v[1].y > y1) y1 = v[1].y; if (v[2].y < y0) y0 = v[2].y; if (v[2].y > y1) y1 = v[2].y;
                if (x1 < tx0 || x0 > tx1 + 1 || y1 < ty0 || y0 > ty1 + 1) continue;
                o[m] = v[0]; o[m + 1] = v[1]; o[m + 2] = v[2]; m += 3;
            }
            if (!m) continue;
            if (m < k->count) { DRAW_TRIS(VCAP + bin_n, m); bin_n += m; st[57] += k->count - m; }
            else DRAW_TRIS(k->first, k->count);
        } else DRAW_TRIS(k->first, k->count);
        ++st[1];
    }
#if PS1GPU_FUSED
    glVertexAttribPointer(&C, 0, 4, GL_SHORT, 0, sizeof(vtx_t), &vs[0].x);
    glVertexAttribPointer(&C, 1, 4, GL_UNSIGNED_BYTE, 1, sizeof(vtx_t), &vs[0].r);
    glVertexAttribPointer(&C, 2, 2, GL_SHORT, 1, sizeof(vtx_t), &vs[0].u);
#endif
    st[14] += api->usec() - t0;
    return 0;
}
/* write back the drawn bbox inside a rendered tile */
static void tile_back(int tr, unsigned r0, unsigned c0, unsigned th, unsigned tw, const uint32_t *target) {
    uint32_t t2 = api->usec();
    int tx0 = (int)(tr ? r0 : c0), ty0 = (int)(tr ? c0 : r0), tx1 = tx0 + (int)(tr ? th : tw) - 1, ty1 = ty0 + (int)(tr ? tw : th) - 1;
    int x0 = dx0 - ax0, y0 = dy0 - ay0, x1 = dx1 - ax0, y1 = dy1 - ay0;
    if (x0 < tx0) x0 = tx0; if (y0 < ty0) y0 = ty0; if (x1 > tx1) x1 = tx1; if (y1 > ty1) y1 = ty1;
    if (x0 > x1 || y0 > y1) return;
    uint16_t *vram = gpu.vram;
    const int vp = (int)vram_pitch();
    const uint32_t *T = (const uint32_t *)CPU(target);
    if (tr) {
        int x = x0;
#define WB_PX(v) ((((v) >> 19) & 31u) | (((v) >> 6) & 0x3e0u) | (((v) << 7) & 0x7c00u))
        if (PS1GPU_WB32_TR) {   /* two target rows (= two VRAM columns) at once: one 32-bit VRAM store per row pair */
            const unsigned n = (unsigned)(y1 - y0 + 1);
            if (((ax0 + x) & 1) && x <= x1) {
                const uint32_t *src = T + (unsigned)(x - tx0) * tw + (unsigned)(y0 - ty0);
                cache_invalidate(src, n * 4u);
                uint16_t *d = vram + (ay0 + y0) * vp + ax0 + x;
                for (unsigned i = 0; i < n; ++i, d += vp) { uint32_t v = src[i]; *d = (uint16_t)WB_PX(v); }
                ++x;
            }
            for (; x + 1 <= x1; x += 2) {
                const uint32_t *a = T + (unsigned)(x - tx0) * tw + (unsigned)(y0 - ty0), *b = a + tw;
                cache_invalidate(a, n * 4u); cache_invalidate(b, n * 4u);
                uint32_t *d = (uint32_t *)(void *)(vram + (ay0 + y0) * vp + ax0 + x);
                for (unsigned i = 0; i < n; ++i, d += vp / 2) {
                    if (!(i & 7u)) { __builtin_prefetch(a + i + 16); __builtin_prefetch(b + i + 16); }
                    uint32_t va = a[i], vb = b[i];
                    *d = WB_PX(va) | WB_PX(vb) << 16;
                }
            }
        }
        for (; x <= x1; ++x) {
            const uint32_t *src = T + (unsigned)(x - tx0) * tw + (unsigned)(y0 - ty0);
            cache_invalidate(src, (unsigned)(y1 - y0 + 1) * 4u);
            uint16_t *d = vram + (ay0 + y0) * vp + ax0 + x;
            for (int y = y0; y <= y1; ++y, d += vp) {
                uint32_t v = *src++;
                *d = (uint16_t)(((v >> 19) & 31u) | ((v >> 6) & 0x3e0u) | ((v << 7) & 0x7c00u));
            }
        }
#undef WB_PX
    } else {
        for (int y = y0; y <= y1; ++y) {
            const uint32_t *src = T + (unsigned)(y - ty0) * tw + (unsigned)(x0 - tx0);
            cache_invalidate(src, (unsigned)(x1 - x0 + 1) * 4u);
            uint16_t *d = vram + (ay0 + y) * vp + ax0 + x0;
            int x = x0;
#define WB_PX(v) ((((v) >> 19) & 31u) | (((v) >> 6) & 0x3e0u) | (((v) << 7) & 0x7c00u))
            if (PS1GPU_WB32) {
                if (((uintptr_t)d & 2u) && x <= x1) { uint32_t v = *src++; *d++ = (uint16_t)WB_PX(v); ++x; }
                uint32_t *d2 = (uint32_t *)d;
                for (; x + 1 <= x1; x += 2, src += 2) { uint32_t a = src[0], b = src[1]; *d2++ = WB_PX(a) | WB_PX(b) << 16; }
                d = (uint16_t *)d2;
            }
            for (; x <= x1; ++x) {
                uint32_t v = *src++;
                *d++ = (uint16_t)WB_PX(v);
            }
        }
    }
    if (PS1GPU_BG_KEEP && bk_cur >= 0) {   /* also into the kept background (area coords, Morton) */
        uint16_t *bg = CPU(bk_tex(bk_cur));
        for (int y = y0; y <= y1; ++y) {
            uint32_t my = myt[y];
            for (int x = x0; x <= x1; ++x) {
                uint32_t v = tr ? T[(unsigned)(x - tx0) * tw + (unsigned)(y - ty0)] : T[(unsigned)(y - ty0) * tw + (unsigned)(x - tx0)];
                bg[mxt[x] | my] = (uint16_t)(0x8000u | ((v >> 9) & 0x7c00u) | ((v >> 6) & 0x3e0u) | ((v >> 3) & 31u));
            }
        }
    }
    st[7] += api->usec() - t2;
}
#ifndef PS1GPU_FAULT_AT
#define PS1GPU_FAULT_AT 0   /* emulator tests only: from this tile on, every tile render fails (checks the unai fallback) */
#endif
static int render_tile(int tr, unsigned r0, unsigned c0, unsigned th, unsigned tw) {   /* draw, wait, write back */
    if (PS1GPU_FAULT_AT && st[18] >= PS1GPU_FAULT_AT) return -99;
    int rc = tile_draw(tr, r0, c0, th, tw, TARGET);
    if (rc) return rc;
    uint32_t t1 = api->usec();
    rc = gl2_nano_end(&B);
    uint32_t t2 = api->usec(); st[6] += t2 - t1;
    if (rc) { st[23] = 0xe0000000u | (t2 - t1); st[24] = gl2_error_site(&C); st[25] = vn; if (api->mbx_timings) api->mbx_timings(&st[26]); return rc; }
    tile_back(tr, r0, c0, th, tw, TARGET);
    return 0;
}
/* the same tiles through the kernel's one-deep render queue, alternating TARGET and TARGET2: while
   the MBX draws tile k the CPU writes back tile k-1 and sends tile k+1. Textures do not change
   inside a scene, as the queue needs. Nonzero: nothing is pending or open, redo the scene in sync. */
static int render_queued(int tr, unsigned rbase, unsigned cbase, unsigned rows, unsigned cols, unsigned th, unsigned tw) {
    unsigned k = 0, pr = 0, pc = 0; uint32_t *pt = 0, *ret; int rc = 0;
    for (unsigned r = 0; r < rows && !rc; r += th)
        for (unsigned c = 0; c < cols; c += tw, ++k) {
            uint32_t *t = (k & 1u) ? TARGET2 : TARGET;
            rc = tile_draw(tr, rbase + r, cbase + c, th, tw, t); ++st[18];
            if (rc) break;
            uint32_t t1 = api->usec();
            rc = gl2_nano_end_queued(&B, &ret);   /* waits for tile k-1, starts tile k */
            uint32_t t2 = api->usec(); st[6] += t2 - t1;
            if (rc) { st[23] = 0xd0000000u | (t2 - t1); st[24] = (uint32_t)gl2_nano_dbg[1]; break; }
            if (pt) tile_back(tr, pr, pc, th, tw, pt);
            pr = rbase + r; pc = cbase + c; pt = t;
        }
    if (!rc && pt) {
        uint32_t t1 = api->usec();
        rc = gl2_nano_finish(&B, &ret);
        uint32_t t2 = api->usec(); st[6] += t2 - t1;
        if (rc) st[23] = 0xc0000000u | (t2 - t1);
        else tile_back(tr, pr, pc, th, tw, pt);
    }
    if (!rc) { ++st[54]; return 0; }
    ++st[55];
#if PS1GPU_CLIENT_ASYNC
    gl2_client_async_on = 0; ++st[70];
#endif
    if (B.fault) gl2_nano_recover(&B);
    else { if (B.frame_open) (void)gl2_nano_end(&B); (void)gl2_nano_finish(&B, &ret); }
    if (st[55] >= 3u) queue_ok = 0;   /* keeps failing: synchronous tiles from now on */
    return rc;
}
static inline unsigned split(unsigned n, unsigned max, unsigned *parts) {   /* tile size (multiple of 16) */
    *parts = (n + max - 1u) / max;
    return ((n + *parts - 1u) / *parts + 15u) & ~15u;
}
static void scene_flush(void) {
    if (!scene) return;
    scene = 0; SS_CLR();
    if (dx0 > dx1 || dy0 > dy1) { vn = nb = 0; bg_pending = 0; return; }
    int sx0 = dx0, sy0 = dy0, sx1 = dx1, sy1 = dy1;   /* the drawn bbox; dx* below: what the MBX renders and writes back */
    int rx0 = ax0, ry0 = ay0, rx1 = ax1, ry1 = ay1;   /* what the background must cover */
    if (PS1GPU_FILLCPU && nfl && nfl <= NFL) {
        /* outside what primitives drew there are only fills: CPU fills, in order; VRAM not filled keeps its contents */
        uint32_t t0 = api->usec();
        int ix0 = px0 > dx0 ? px0 : dx0, iy0 = py0 > dy0 ? py0 : dy0, ix1 = px1 < dx1 ? px1 : dx1, iy1 = py1 < dy1 ? py1 : dy1;
        if (ix0 > ix1 || iy0 > iy1) { ix0 = iy0 = 1; ix1 = iy1 = 0; }
        const unsigned vp = vram_pitch();
        for (unsigned f = 0; f < nfl; ++f) {
            uint32_t c2 = (uint32_t)fl[f].c * 0x10001u;
            for (int y = fl[f].y0; y <= fl[f].y1; ++y) {
                uint16_t *row = gpu.vram + y * vp;
                int a0 = fl[f].x0, a1 = fl[f].x1, b0 = 1, b1 = 0;
                if (y >= iy0 && y <= iy1) { b0 = ix1 + 1 > a0 ? ix1 + 1 : a0; b1 = a1; a1 = ix0 - 1 < a1 ? ix0 - 1 : a1; }
                for (int r = 0; r < 2; ++r, a0 = b0, a1 = b1) {
                    int x = a0;
                    if (x > a1) continue;
                    if (x & 1) row[x++] = (uint16_t)c2;
                    for (; x + 1 <= a1; x += 2) *(uint32_t *)&row[x] = c2;
                    if (x <= a1) row[x] = (uint16_t)c2;
                }
            }
        }
        st[58] += api->usec() - t0; ++st[59];
        dx0 = ix0; dy0 = iy0; dx1 = ix1; dy1 = iy1; rx0 = ix0; ry0 = iy0; rx1 = ix1; ry1 = iy1;
        if (ix0 > ix1) {   /* fills only: nothing for the MBX */
            vn = nb = 0; bg_pending = 0;
            tex_invalidate(sx0, sy0, sx1, sy1);
            return;
        }
    }
    if (bg_pending) {   /* PS1GPU_LAZY_BG: fills hide the area's old contents (where the MBX renders): no conversion, no quad */
        bg_pending = 0;
        if (cv_x0 <= rx0 && cv_y0 <= ry0 && cv_x1 >= rx1 && cv_y1 >= ry1) { bt[0].count = 0; ++st[56]; }
        else bg_upload();
    }
    if (!nb && dx0 == sx0 && dy0 == sy0 && dx1 == sx1 && dy1 == sy1) {   /* only the clearing fill: no GPU pass, fill VRAM on the CPU */
        uint32_t t0 = api->usec();
        const unsigned vp = vram_pitch();
        for (int y = dy0; y <= dy1; ++y) { uint16_t *d = gpu.vram + y * vp; for (int x = dx0; x <= dx1; ++x) d[x & 1023] = clear_vram; }
        tex_invalidate(dx0, dy0, dx1, dy1); ++st[44]; st[7] += api->usec() - t0;
        return;
    }
    /* only the drawn bbox needs rendering; pick the orientation with fewer tiles (transposed on a tie) */
    unsigned bx = (unsigned)(dx0 - ax0), by = (unsigned)(dy0 - ay0), w = (unsigned)(dx1 - dx0 + 1), h = (unsigned)(dy1 - dy0 + 1);
    unsigned trn, trm, nrn, nrm;
    unsigned tr_rows = split(w, 432u, &trn), tr_cols = split(h, 240u, &trm);
    unsigned nr_rows = split(h, 432u, &nrn), nr_cols = split(w, 240u, &nrm);
    int tr = trn * trm <= nrn * nrm;
    unsigned rows = tr ? w : h, cols = tr ? h : w, th = tr ? tr_rows : nr_rows, tw = tr ? tr_cols : nr_cols;
    unsigned rbase = tr ? bx : by, cbase = tr ? by : bx;
    if (queue_ok && (rows > th || cols > tw) && !render_queued(tr, rbase, cbase, rows, cols, th, tw)) goto done;
    for (unsigned r = 0; r < rows; r += th)
        for (unsigned c = 0; c < cols; c += tw) {
            int rc = render_tile(tr, rbase + r, cbase + c, th, tw); ++st[18];
            if (rc && (!B.fault || gl2_nano_recover(&B) == GL2_NANO_OK)) {   /* one retry: a lost scene, not a dead GPU */
#if PS1GPU_CLIENT_ASYNC
                gl2_client_async_on = 0; ++st[70];   /* the retry, and everything after it, stores the FIFO words with the CPU */
#endif
                ++st[38]; rc = render_tile(tr, rbase + r, cbase + c, th, tw);
            }
            if (rc) { gpu_fault(rc); return; }
        }
done:
    vn = nb = 0;
    dx0 = sx0; dy0 = sy0; dx1 = sx1; dy1 = sy1;
    int keep = PS1GPU_BG_KEEP && bk_cur >= 0 && bk[bk_cur].live;
    tex_invalidate(dx0, dy0, dx1, dy1);
    if (keep) {   /* the write-back kept it current: the MBX reads it next */
        uint32_t t0 = api->usec();
        bk[bk_cur].live = 1;
        cache_clean(bk_tex(bk_cur), ((mxt[ax1 - ax0] | myt[ay1 - ay0]) + 1u) * 2u);
        st[68] += api->usec() - t0;
    }
}
static inline void grow(int x0, int y0, int x1, int y1) {   /* VRAM rect drawn, clipped to the area */
    if (x0 < ax0) x0 = ax0; if (y0 < ay0) y0 = ay0; if (x1 > ax1) x1 = ax1; if (y1 > ay1) y1 = ay1;
    if (x0 > x1 || y0 > y1) return;
    if (dx0 > dx1) { dx0 = x0; dy0 = y0; dx1 = x1; dy1 = y1; return; }
    if (x0 < dx0) dx0 = x0; if (y0 < dy0) dy0 = y0; if (x1 > dx1) dx1 = x1; if (y1 > dy1) dy1 = y1;
}
static inline void pgrow(int x0, int y0, int x1, int y1) {   /* PS1GPU_FILLCPU: what primitives drew, clipped to the area */
    if (x0 < ax0) x0 = ax0; if (y0 < ay0) y0 = ay0; if (x1 > ax1) x1 = ax1; if (y1 > ay1) y1 = ay1;
    if (x0 > x1 || y0 > y1) return;
    if (px0 > px1) { px0 = x0; py0 = y0; px1 = x1; py1 = y1; return; }
    if (x0 < px0) px0 = x0; if (y0 < py0) py0 = y0; if (x1 > px1) px1 = x1; if (y1 > py1) py1 = y1;
}
static inline int overlaps_drawn(int x0, int y0, int x1, int y1) {
    return scene && dx0 <= dx1 && !(x1 < dx0 || x0 > dx1 || y1 < dy0 || y0 > dy1);
}
static inline void put(vtx_t *o, int row, int col, unsigned u, unsigned v, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    o->x = (int16_t)row; o->y = (int16_t)col; o->z = 0; o->w = 1; o->r = r; o->g = g; o->b = b; o->a = a; o->u = uvq(u); o->v = uvq(v);
}
static void push_quad_raw(int r0, int c0, int r1, int c1, int u0, int v0, int u1, int v1, uint8_t r, uint8_t g, uint8_t b, uint8_t a, unsigned blend) {
    /* positions in target rows (x) / columns (y); UVs in 1/2048 of the bound texture */
    vtx_t *o = reserve(6, blend);
    int16_t R[6] = { (int16_t)r0, (int16_t)r1, (int16_t)r0, (int16_t)r1, (int16_t)r1, (int16_t)r0 };
    int16_t Cc[6] = { (int16_t)c0, (int16_t)c0, (int16_t)c1, (int16_t)c0, (int16_t)c1, (int16_t)c1 };
    int U[6] = { u0, u1, u0, u1, u1, u0 }, V[6] = { v0, v0, v1, v0, v1, v1 };
    for (unsigned i = 0; i < 6; ++i) {
        o[i].x = R[i]; o[i].y = Cc[i]; o[i].z = 0; o[i].w = 1; o[i].r = r; o[i].g = g; o[i].b = b; o[i].a = a;
        int q = U[i] * 16; o[i].u = (int16_t)(q > 32767 ? 32767 : q); q = V[i] * 16; o[i].v = (int16_t)(q > 32767 ? 32767 : q);
    }
    note(o, 6);
}

/* ---------- primitives ---------- */
typedef struct { int x, y; uint8_t r, g, b, u, v; } pv_t;
static int sub_poly(const pv_t *p, unsigned n) {
    if (!sub_on || !scene) return 0;
    int x0 = p[0].x, x1 = p[0].x, y0 = p[0].y, y1 = p[0].y;
    for (unsigned i = 1; i < n; ++i) { if (p[i].x < x0) x0 = p[i].x; if (p[i].x > x1) x1 = p[i].x; if (p[i].y < y0) y0 = p[i].y; if (p[i].y > y1) y1 = p[i].y; }
    return sub_check(x0, y0, x1, y1);
}
#if PS1GPU_SUBAREA && PS1GPU_LINES
static inline int seg_step(int d, int k, int n) { return d >= 0 ? (2 * d * k + n) / (2 * n) : -((2 * -d * k + n) / (2 * n)); }
static inline uint8_t seg_mix(uint8_t a, uint8_t b, int k, int n) { return (uint8_t)(a + ((int)b - (int)a) * k / n); }
/* a line segment that crosses the edge of the smaller draw area: its ends move to its first and last pixel
   inside (one pixel per major-axis step), colours with them. 0: no pixel inside */
static int sub_clip_seg(pv_t *s0, pv_t *s1) {
    int dx = s1->x - s0->x, dy = s1->y - s0->y, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int n = adx > ady ? adx : ady, first = -1, last = -1;
    if (!n) return s0->x >= sb_x0 && s0->x <= sb_x1 && s0->y >= sb_y0 && s0->y <= sb_y1;
    for (int k = 0; k <= n; ++k) {
        int x = s0->x + seg_step(dx, k, n), y = s0->y + seg_step(dy, k, n);
        if (x >= sb_x0 && x <= sb_x1 && y >= sb_y0 && y <= sb_y1) { if (first < 0) first = k; last = k; }
    }
    if (first < 0) return 0;
    pv_t a = *s0, b = *s1;
    s0->x = a.x + seg_step(dx, first, n); s0->y = a.y + seg_step(dy, first, n);
    s0->r = seg_mix(a.r, b.r, first, n); s0->g = seg_mix(a.g, b.g, first, n); s0->b = seg_mix(a.b, b.b, first, n);
    s1->x = a.x + seg_step(dx, last, n); s1->y = a.y + seg_step(dy, last, n);
    s1->r = seg_mix(a.r, b.r, last, n); s1->g = seg_mix(a.g, b.g, last, n); s1->b = seg_mix(a.b, b.b, last, n);
    return 1;
}
#endif
/* one pass of a polygon: n = 3 or 4 vertices (quad: 0 1 2, 1 3 2) */
static void emit_poly(const pv_t *p, unsigned n, int slot, unsigned blend, unsigned cmul, unsigned cdiv, uint8_t alpha, int raw) {
    unsigned bu, bv, sc = 1;   /* sc: 1/2048 units per texel of the atlas used */
#if PS1GPU_TEXWIN
    if (slot >= 0) { cur_tex = 0; bu = (unsigned)(int)twe[slot].bu; bv = (unsigned)(int)twe[slot].bv; }
    else { bu = WHITE_U; bv = WHITE_V; }
#else
    if (slot >= NSLOT1) { cur_tex = 3; sc = 2; bu = (unsigned)((slot - NSLOT1) & 3) * 256u; bv = (unsigned)((slot - NSLOT1) >> 2) * 256u; }
    else if (slot >= 0) { cur_tex = 0; bu = (unsigned)(slot & 7) * 256u; bv = (unsigned)(slot >> 3) * 256u; }
    else if (cur_tex == 3) { sc = 2; bu = bv = WHITE2 / 2; }   /* untextured: either atlas's white, no batch break */
    else { bu = WHITE_U; bv = WHITE_V; }
#endif
    static const uint8_t order[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };
    for (unsigned t = 0; t < (n == 4 ? 2u : 1u); ++t) {
        const pv_t *a = &p[order[t][0]], *b = &p[order[t][1]], *c = &p[order[t][2]];
        int minx = a->x, maxx = a->x, miny = a->y, maxy = a->y;
        if (b->x < minx) minx = b->x; if (b->x > maxx) maxx = b->x; if (c->x < minx) minx = c->x; if (c->x > maxx) maxx = c->x;
        if (b->y < miny) miny = b->y; if (b->y > maxy) maxy = b->y; if (c->y < miny) miny = c->y; if (c->y > maxy) maxy = c->y;
        if (maxx - minx > 1023 || maxy - miny > 511) continue;   /* the PS1 GPU skips these */
        grow(minx, miny, maxx - 1, maxy - 1);
        if (PS1GPU_FILLCPU) pgrow(minx, miny, maxx - 1, maxy - 1);
        const pv_t *q3[3] = { a, b, c };
        vtx_t *o = reserve(3, blend);
        for (unsigned i = 0; i < 3; ++i) {
            const pv_t *q = q3[i];
            uint8_t r, g, bb;
            if (raw) r = g = bb = (uint8_t)(128u * cmul / cdiv);
            else { r = (uint8_t)(q->r * cmul / cdiv); g = (uint8_t)(q->g * cmul / cdiv); bb = (uint8_t)(q->b * cmul / cdiv); }
            put(&o[i], q->x - ax0, q->y - ay0, (slot >= 0 ? bu + q->u : bu) * sc, (slot >= 0 ? bv + q->v : bv) * sc, r, g, bb, alpha);
        }
        note(o, 3);
    }
}
/* the passes of one primitive. tex: texpage (bits 0-8 of E1 layout), clut; semi: -1 opaque or mode 0-3 */
static int draw_prim(const pv_t *p, unsigned n, int textured, int raw, int semi, uint32_t tpage, uint32_t clut) {
    int slotA = -1, slotN = -1, slotS = -1, slotM = -1;
    if (textured) {
        unsigned u0 = 255, u1 = 0, v0 = 255, v1 = 0;
        for (unsigned i = 0; i < n; ++i) { if (p[i].u < u0) u0 = p[i].u; if (p[i].u > u1) u1 = p[i].u; if (p[i].v < v0) v0 = p[i].v; if (p[i].v > v1) v1 = p[i].v; }
        unsigned depth = (tpage >> 7) & 3u; if (depth == 3) depth = 2;
        uint32_t base = (tpage & 0x1ffu & ~0x60u) | (depth << 7), cl = depth < 2 ? (clut & 0x7fffu) : 0u, k2 = ex[2] & 0xfffffu;
        /* sampling what this scene has drawn (render to texture): put the scene in VRAM first */
        unsigned tx = (tpage & 15u) * 64u, ty = ((tpage >> 4) & 1u) * 256u, wide = depth == 0 ? 64u : depth == 1 ? 128u : 256u;
        int hz = overlaps_drawn((int)tx, (int)ty, (int)(tx + wide - 1u), (int)(ty + 255u));
        if (depth < 2) { int cx = (int)((cl & 63u) * 16u), cy = (int)((cl >> 6) & 511u); hz |= overlaps_drawn(cx, cy, cx + (depth ? 255 : 15), cy); }
        if (hz) { ++st[12]; scene_flush(); if (!on) return -1; if (scene_open(0, 0)) return -1; }
#define GET(var, out) do { out = tex_get(base | (var) << 9 | cl << 16, k2, u0, u1, v0, v1); if (out < 0) return -1; } while (0)
        if (semi < 0) GET(V_A, slotA);
        else {
            GET(V_N, slotN); GET(V_S, slotS);
            if (semi == 2) GET(V_M, slotM);   /* slots taken above are in scene_slots: not evicted here */
        }
#undef GET
    }
    ++st[0];
    if (semi < 0) { emit_poly(p, n, textured ? slotA : -1, BL_ALPHA, 1, textured ? 1 : 2, 128, textured && raw); return 0; }
    if (!textured) {
        switch (semi) {
        case 0: emit_poly(p, n, -1, BL_ALPHA, 1, 2, 64, 0); break;
        case 1: emit_poly(p, n, -1, BL_ADD, 1, 2, 128, 0); break;
        case 3: emit_poly(p, n, -1, BL_ADD, 1, 8, 128, 0); break;
        default: emit_poly(p, n, -1, BL_INVERT, 1, 1, 128, 1);   /* white: 1 - B */
                 emit_poly(p, n, -1, BL_ADD, 1, 2, 128, 0);       /* + F */
                 emit_poly(p, n, -1, BL_INVERT, 1, 1, 128, 1);   /* B - F */
        }
        return 0;
    }
    emit_poly(p, n, slotN, BL_ALPHA, 1, 1, 128, raw);   /* texels without STP: opaque */
    switch (semi) {
    case 0: emit_poly(p, n, slotS, BL_ALPHA, 1, 1, 64, raw); break;
    case 1: emit_poly(p, n, slotS, BL_ADD, 1, 1, 128, raw); break;
    case 3: emit_poly(p, n, slotS, BL_ADD, 1, 4, 128, raw); break;
    default: emit_poly(p, n, slotM, BL_INVERT, 1, 1, 128, 1);
             emit_poly(p, n, slotS, BL_ADD, 1, 1, 128, raw);
             emit_poly(p, n, slotM, BL_INVERT, 1, 1, 128, 1);
    }
    return 0;
}
static inline int sx11(uint32_t v) { return (int)(v << 21) >> 21; }
static inline void vtx(pv_t *o, uint32_t w) {
    int ox = sx11(ex[5] & 0x7ffu), oy = sx11((ex[5] >> 11) & 0x7ffu);
    o->x = sx11(w & 0xffffu) + ox; o->y = sx11(w >> 16) + oy;
}
static inline void col(pv_t *o, uint32_t w) { o->r = (uint8_t)w; o->g = (uint8_t)(w >> 8); o->b = (uint8_t)(w >> 16); }

/* one textured-or-not sprite (no wrap inside the page) as a quad; 0 drawn, 1 the CPU must draw it */
static int sprite_piece(pv_t *p, unsigned w, unsigned h, unsigned u, unsigned v, int textured, int raw, int semi, uint32_t clut) {
    int x0 = p[0].x, y0 = p[0].y;
    p[1] = p[0]; p[2] = p[0]; p[3] = p[0];
    p[1].x = x0 + (int)w; p[2].y = y0 + (int)h; p[3].x = x0 + (int)w; p[3].y = y0 + (int)h;
    if (textured) {
        /* UV of the last texel is u + w - 1: keep the 8-bit vertex fields for the block range,
           the right/bottom edges (u + w) are put through as the quad's far side below */
        p[0].u = p[2].u = (uint8_t)u; p[1].u = p[3].u = (uint8_t)(u + w - 1u);
        p[0].v = p[1].v = (uint8_t)v; p[2].v = p[3].v = (uint8_t)(v + h - 1u);
    }
    if (!scene && scene_open(0, 0)) return 1;
    unsigned nv0 = vn; uint32_t prims0 = st[0], ser0 = serial;
    if (draw_prim(p, 4, textured, raw, semi, ex[1] & 0x1ffu, clut)) return 1;
    if (textured && st[0] != prims0 && serial == ser0) {   /* widen the far edges by one texel in every pass just emitted */
        for (unsigned kb = nb; kb-- > 0 && bt[kb].first + bt[kb].count > nv0;) {   /* one texel: 16, or 32 in atlas 2 */
            int d = bt[kb].tex == 3 ? 32 : 16;
            for (unsigned i = bt[kb].first > nv0 ? bt[kb].first : nv0; i < bt[kb].first + bt[kb].count; ++i) {
                vtx_t *o = &vs[i];
                if (o->x == x0 + (int)w - ax0) o->u = (int16_t)(o->u + d > 32767 ? 32767 : o->u + d);
                if (o->y == y0 + (int)h - ay0) o->v = (int16_t)(o->v + d > 32767 ? 32767 : o->v + d);
            }
        }
    }
    return 0;
}
/* 0: drawn (or nothing to draw); 1: the CPU must draw this command */
static int gpu_cmd(const uint32_t *l, unsigned cmd) {
    if (ex[6] & 3u) { ++st[16]; return 1; }
    if (!area_ok()) {
        if (PS1GPU_EMPTYAREA && cmd >= 0x20u && cmd < 0x80u) {   /* an inverted (empty) draw area: unai draws nothing */
            int x0, y0, x1, y1; area_of_regs(&x0, &y0, &x1, &y1);
            if (x1 < x0 || y1 < y0) {
                if (cmd < 0x40u && (cmd & 4u)) ex[1] = (ex[1] & ~0x1ffu) | ((l[(cmd & 0x10u) ? 5 : 4] >> 16) & 0x1ffu);   /* a textured polygon still sets the texture page */
                return 0;
            }
        }
        ++st[15]; return 1;
    }
    if (scene && !room()) { ++st[19]; scene_flush(); if (!on) return 1; scene_open(0, 0); }
    if (cmd == 0x02) {
        int x = (int)(l[1] & 0x3f0u), y = (int)((l[1] >> 16) & 0x1ffu);
        int w = (int)(((l[2] & 0x3ffu) + 15u) & ~15u), h = (int)((l[2] >> 16) & 0x1ffu);
        if (!w || !h) return 0;
        int fx0, fy0, fx1, fy1; area_of_regs(&fx0, &fy0, &fx1, &fy1);
        if (x < fx0 || y < fy0 || x + w - 1 > fx1 || y + h - 1 > fy1) return 1;   /* outside the area: CPU fill */
        uint32_t c = l[0];
        if (!scene && x == fx0 && y == fy0 && x + w - 1 == fx1 && y + h - 1 == fy1) {
            /* covers the area: the scene's clear colour (ARGB, 5-bit like VRAM) */
            uint32_t r = c & 0xf8u, g = (c >> 8) & 0xf8u, b = (c >> 16) & 0xf8u;
            if (scene_open(1, 0xff000000u | (r | r >> 5) << 16 | (g | g >> 5) << 8 | (b | b >> 5))) return 1;
            grow(x, y, x + w - 1, y + h - 1);
            return 0;
        }
        if (!scene && scene_open(0, 0)) return 1;
        grow(x, y, x + w - 1, y + h - 1);
        if (bg_pending) cover(x, y, x + w - 1, y + h - 1);
        if (nfl < NFL) { fl[nfl].x0 = (int16_t)x; fl[nfl].y0 = (int16_t)y; fl[nfl].x1 = (int16_t)(x + w - 1); fl[nfl].y1 = (int16_t)(y + h - 1);
                         fl[nfl].c = (uint16_t)(((c >> 3) & 31u) | ((c >> 6) & 0x3e0u) | ((c >> 9) & 0x7c00u)); }
        ++nfl;
        { int wu = cur_tex == 3 ? WHITE2 : WHITE_U, wv = cur_tex == 3 ? WHITE2 : WHITE_V;
        push_quad_raw(x - ax0, y - ay0, x + w - ax0, y + h - ay0, wu, wv, wu, wv,
                      (uint8_t)((c & 0xffu) >> 1), (uint8_t)(((c >> 8) & 0xffu) >> 1), (uint8_t)(((c >> 16) & 0xffu) >> 1), 128, BL_ALPHA); }
        ++st[0];
        return 0;
    }
    if (cmd >= 0x20 && cmd < 0x40) {
        pv_t p[4]; unsigned n = (cmd & 8u) ? 4u : 3u;
        int textured = (cmd & 4u) != 0, gouraud = (cmd & 0x10u) != 0, raw = textured && (cmd & 1u), semi = -1;
        unsigned k = 1; uint32_t tpage = ex[1], clut = 0;
        col(&p[0], l[0]);
        for (unsigned i = 0; i < n; ++i) {
            if (i && gouraud) col(&p[i], l[k++]); else if (i) p[i] = (pv_t){ .r = p[0].r, .g = p[0].g, .b = p[0].b };
            vtx(&p[i], l[k++]);
            if (textured) {
                uint32_t w = l[k++]; p[i].u = (uint8_t)w; p[i].v = (uint8_t)(w >> 8);
                if (i == 0) clut = w >> 16;
                if (i == 1) tpage = w >> 16;
            }
        }
        if (textured) ex[1] = (ex[1] & ~0x1ffu) | (tpage & 0x1ffu);
        if (cmd & 2u) semi = (int)((tpage >> 5) & 3u);
        if (PS1GPU_SUBAREA) { int s_ = sub_poly(p, n); if (s_) return s_ > 0; }
        if (!scene && scene_open(0, 0)) return 1;
        if (draw_prim(p, n, textured, raw, semi, tpage, clut)) return 1;
        return 0;
    }
    if (cmd >= 0x60 && cmd < 0x80) {
        pv_t p[4]; int textured = (cmd & 4u) != 0, raw = textured && (cmd & 1u), semi = (cmd & 2u) ? (int)((ex[1] >> 5) & 3u) : -1;
        unsigned k = 1, w, h, u = 0, v = 0; uint32_t clut = 0;
        col(&p[0], l[0]); vtx(&p[0], l[k++]);
        if (textured) { uint32_t t = l[k++]; u = t & 0xffu; v = (t >> 8) & 0xffu; clut = t >> 16; }
        switch ((cmd >> 3) & 3u) {
        case 0: w = l[k] & 0x3ffu; h = (l[k] >> 16) & 0x1ffu; break;
        case 1: w = h = 1; break;
        case 2: w = h = 8; break;
        default: w = h = 16; break;
        }
        if (!w || !h) return 0;
#if PS1GPU_SUBAREA
        if (sub_on && scene && !(ex[1] & 0x3000u)) {   /* crossing the smaller draw area: cut to it (exact for a sprite) */
            int x0 = p[0].x, y0 = p[0].y, x1 = x0 + (int)w, y1 = y0 + (int)h;
            int cx0 = x0 < sb_x0 ? sb_x0 : x0, cy0 = y0 < sb_y0 ? sb_y0 : y0, cx1 = x1 > sb_x1 + 1 ? sb_x1 + 1 : x1, cy1 = y1 > sb_y1 + 1 ? sb_y1 + 1 : y1;
            if (cx0 >= cx1 || cy0 >= cy1) return 0;   /* wholly outside: unai draws nothing */
            u = (u + (unsigned)(cx0 - x0)) & 0xffu; v = (v + (unsigned)(cy0 - y0)) & 0xffu;
            p[0].x = cx0; p[0].y = cy0; w = (unsigned)(cx1 - cx0); h = (unsigned)(cy1 - cy0);
        }
#endif
        if (textured && (u + w > 256u || v + h > 256u) && (!PS1GPU_SPRWRAP || w > 256u || h > 256u)) return 1;   /* wraps inside the page: CPU */
        if (ex[1] & 0x3000u) return 1;                                 /* flipped sprites: CPU */
        if (PS1GPU_SUBAREA && sub_on) { int s_ = sub_check(p[0].x, p[0].y, p[0].x + (int)w, p[0].y + (int)h); if (s_) return s_ > 0; }
        if (!PS1GPU_SPRWRAP || !textured || (u + w <= 256u && v + h <= 256u)) return sprite_piece(p, w, h, u, v, textured, raw, semi, clut);
        {   /* PS1GPU_SPRWRAP: UVs wrap at 256 inside the page: up to 4 pieces, each without a wrap */
            unsigned wa = u + w > 256u ? 256u - u : w, ha = v + h > 256u ? 256u - v : h;
            int x0 = p[0].x, y0 = p[0].y; ++st[60];
            for (unsigned py = 0; py < 2u; ++py)
                for (unsigned px = 0; px < 2u; ++px) {
                    unsigned pw = px ? w - wa : wa, ph = py ? h - ha : ha;
                    if (!pw || !ph) continue;
                    pv_t q[4]; q[0] = p[0]; q[0].x = x0 + (px ? (int)wa : 0); q[0].y = y0 + (py ? (int)ha : 0);
                    if (sprite_piece(q, pw, ph, px ? 0u : u, py ? 0u : v, textured, raw, semi, clut)) return 1;   /* (pieces drawn before stay: a rare double draw) */
                }
            return 0;
        }
        return 0;
    }
#if PS1GPU_LINES
    if (cmd >= 0x40 && cmd < 0x60) {
        /* one pixel per step of the major axis, both ends included: a parallelogram one pixel thick
           across the minor axis holds exactly one pixel centre per column (or row) */
        int gouraud = (cmd & 0x10u) != 0, poly = (cmd & 8u) != 0, semi = (cmd & 2u) ? (int)((ex[1] >> 5) & 3u) : -1;
        unsigned k = 1, nseg = 0;
        pv_t a, b; col(&a, l[0]); vtx(&a, l[k++]);
        for (;;) {
            if (gouraud) { if (nseg && poly && (l[k] & 0xf000f000u) == 0x50005000u) break; col(&b, l[k++]); } else { b.r = a.r; b.g = a.g; b.b = a.b; }
            if (poly && nseg && !gouraud && (l[k] & 0xf000f000u) == 0x50005000u) break;
            vtx(&b, l[k++]);
            int dx = b.x - a.x, dy = b.y - a.y, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
            pv_t ca = a, cb = b; int keep = adx < 1024 && ady < 512;
#if PS1GPU_SUBAREA
            if (keep && sub_on && scene && !(a.x >= sb_x0 && a.x <= sb_x1 && a.y >= sb_y0 && a.y <= sb_y1 &&
                                             b.x >= sb_x0 && b.x <= sb_x1 && b.y >= sb_y0 && b.y <= sb_y1)) {
                keep = sub_clip_seg(&ca, &cb);
                dx = cb.x - ca.x; dy = cb.y - ca.y;
            }
#endif
            if (keep) {
                const pv_t *s0 = &ca, *s1 = &cb; pv_t p[4];
                if (adx >= ady) {
                    if (dx < 0) { s0 = &cb; s1 = &ca; }
                    p[0] = *s0; p[2] = *s0; p[2].y += 1; p[1] = *s1; p[1].x += 1; p[3] = p[1]; p[3].y += 1;
                } else {
                    if (dy < 0) { s0 = &cb; s1 = &ca; }
                    p[0] = *s0; p[1] = *s0; p[1].x += 1; p[2] = *s1; p[2].y += 1; p[3] = p[2]; p[3].x += 1;
                }
                if (scene && !room()) { ++st[19]; scene_flush(); if (!on) return 1; }   /* long polyline (segments drawn stay) */
                int s_ = PS1GPU_SUBAREA ? sub_poly(p, 4) : 0;
                if (s_ > 0) return 1;
                if (!s_) {
                    if (!scene && scene_open(0, 0)) return 1;
                    if (draw_prim(p, 4, 0, 0, semi, ex[1], 0)) return 1;
                    ++st[61];
                }
            }
            ++nseg; a = b;
            if (!poly) break;
        }
        return 0;
    }
#endif
    return 1;
}

static void sync_unai(void) {
    if (unai_stale) { __real_renderer_sync_ecmds(ex); unai_stale = 0; }
}
static int cmd_words(const uint32_t *l, int left, unsigned cmd) {   /* words of the command at l, 0: incomplete */
    int len = 1 + cmd_lengths[cmd];
    if (cmd >= 0x48 && cmd < 0x50) {
        for (int nv = 2;; ++nv) { if (nv + 1 >= left) return 0; if ((l[nv + 1] & 0xf000f000u) == 0x50005000u) { len = nv + 2; break; } }
    } else if (cmd >= 0x58 && cmd < 0x60) {
        for (int nv = 2;; ++nv) { if (nv * 2 >= left) return 0; if ((l[nv * 2] & 0xf000f000u) == 0x50005000u) { len = nv * 2 + 1; break; } }
    }
    return len <= left ? len : 0;
}
static inline unsigned cost(unsigned cmd, const uint32_t *l) {
    if (cmd == 0x02) return 23u + (4u + (((l[2] & 0x3ffu) + 15u) / 16u)) * ((l[2] >> 16) & 0x1ffu);
    if (cmd >= 0x20 && cmd < 0x40) return 23u + ((cmd & 0x14u) == 0x14u ? 225u : (cmd & 0x10u) ? 144u : (cmd & 4u) ? 90u : 0u);
    if (cmd >= 0x40 && cmd < 0x60) return 8u;
    if (cmd >= 0x60 && cmd < 0x80) {
        unsigned w = 16, h = 16;
        if (((cmd >> 3) & 3u) == 0) { const uint32_t s = l[(cmd & 4u) ? 3 : 2]; w = s & 0x3ffu; h = (s >> 16) & 0x1ffu; }
        else if (((cmd >> 3) & 3u) == 1) w = h = 1; else if (((cmd >> 3) & 3u) == 2) w = h = 8;
        return 8u + (w / 2u) * h;
    }
    return 0;
}
static int cmd_list(uint32_t *list, int count, uint32_t *ex_regs, int *cycles_sum, int *cycles_last, int *last_cmd) {
    ex = ex_regs;
    if (!on) { sync_unai(); return __real_renderer_do_cmd_list(list, count, ex_regs, cycles_sum, cycles_last, last_cmd); }
    uint32_t t_in = api->usec(), t_flush = st[6] + st[7] + st[14];
    int pos = 0, sum = 0, cyc = *cycles_last; int cmd = 0;
    while (pos < count) {
        uint32_t *l = list + pos;
        cmd = (int)(l[0] >> 24);
        if (cmd == 0x1f || (cmd >= 0x80 && cmd < 0xe0)) break;   /* gpulib's */
        int len = cmd_words(l, count - pos, (unsigned)cmd);
        if (!len) { cmd = -1; break; }
        if (cmd >= 0xe1 && cmd <= 0xe6) {
            uint32_t w = l[0];
            if ((cmd == 0xe3 || cmd == 0xe4) && w != ex_regs[cmd & 7]) {
                int nx0, ny0, nx1, ny1, keep = 0;
                if (PS1GPU_SUBAREA && scene) {   /* inside the scene's area: keep the scene, primitives are checked against it */
                    uint32_t o = ex_regs[cmd & 7]; ex_regs[cmd & 7] = w;
                    area_of_regs(&nx0, &ny0, &nx1, &ny1); ex_regs[cmd & 7] = o;
                    if (nx0 <= nx1 && ny0 <= ny1 && nx0 >= ax0 && ny0 >= ay0 && nx1 <= ax1 && ny1 <= ay1) {
                        keep = 1; sb_x0 = nx0; sb_y0 = ny0; sb_x1 = nx1; sb_y1 = ny1;
                        sub_on = !(nx0 == ax0 && ny0 == ay0 && nx1 == ax1 && ny1 == ay1);
                    }
                }
                if (!keep) scene_flush();   /* new draw area: new scene */
            }
            ex_regs[cmd & 7] = w; unai_stale = 1;
        } else if (cmd == 0x02 || (cmd >= 0x20 && cmd < 0x80)) {
            sum += cyc; cyc = (int)cost((unsigned)cmd, l);
            uint32_t m0 = st[15] + st[16];
            if (!on || gpu_cmd(l, (unsigned)cmd)) {
                if (on && st[15] + st[16] == m0) ++st[17];
                /* the CPU draws it into VRAM: everything before it must be there first */
                scene_flush();
                sync_unai();
                int a = 0, b = 0, c = 0;
                __real_renderer_do_cmd_list(l, len, ex_regs, &a, &b, &c);
                ++st[4]; st[49] = l[0]; st[50] = len > 1 ? l[1] : 0; st[51] = len > 2 ? l[2] : 0; st[52] = ex_regs[3]; st[53] = ex_regs[4];
                if (cmd == 0x02) {
                    int x = (int)(l[1] & 0x3f0u), y = (int)((l[1] >> 16) & 0x1ffu), w = (int)(((l[2] & 0x3ffu) + 15u) & ~15u), h = (int)((l[2] >> 16) & 0x1ffu);
                    tex_invalidate(x, y, x + w - 1, y + h - 1);
                    if (PS1GPU_FILL_CLEAR && w && h && x + w <= 1024 && y + h <= 512) {
                        uint32_t c = l[0], r = c & 0xf8u, g = (c >> 8) & 0xf8u, b = (c >> 16) & 0xf8u;
                        solid.x0 = x; solid.y0 = y; solid.x1 = x + w - 1; solid.y1 = y + h - 1; solid.live = 1;
                        solid.argb = 0xff000000u | (r | r >> 5) << 16 | (g | g >> 5) << 8 | (b | b >> 5);
                    }
                } else { int x0, y0, x1, y1; area_of_regs(&x0, &y0, &x1, &y1); tex_invalidate(x0, y0, x1, y1); }
            }
        }
        pos += len;
    }
    *cycles_sum += sum; *cycles_last = cyc; *last_cmd = cmd;
    st[20] += api->usec() - t_in - (st[6] + st[7] + st[14] - t_flush);
    return pos;
}
/* render time, either renderer (the auto choice): command lists and flushes from gpulib */
#define TIMED(stmt) do { if (timing) { stmt; } else { uint32_t t0_ = api ? api->usec() : 0u; timing = 1; stmt; timing = 0; if (api) rt += api->usec() - t0_; } } while (0)
int ps1gpu_cmd_list(uint32_t *list, int count, uint32_t *ex_regs, int *cycles_sum, int *cycles_last, int *last_cmd) {
    int r; TIMED(r = cmd_list(list, count, ex_regs, cycles_sum, cycles_last, last_cmd)); return r;
}
static void flush_out(void) {   /* a flush from gpulib (outside a command list): its own time but the tile parts -> st[67] */
    uint32_t t0 = api->usec(), p0 = st[6] + st[7] + st[14];
    scene_flush();
    st[67] += api->usec() - t0 - (st[6] + st[7] + st[14] - p0);
}
void __wrap_renderer_flush_queues(void) { if (on) TIMED(flush_out()); __real_renderer_flush_queues(); }
void __wrap_renderer_update_caches(int x, int y, int w, int h, int state_changed) {
    if (w > 0 && h > 0) {
        int x1 = x + w - 1, y1 = y + h - 1;
        if (x1 > 1023) { tex_invalidate(0, y, x1 - 1024, y1 > 511 ? 511 : y1); x1 = 1023; }
        if (y1 > 511) { tex_invalidate(x, 0, x1, y1 - 512); y1 = 511; }
        tex_invalidate(x, y, x1, y1);
    }
    __real_renderer_update_caches(x, y, w, h, state_changed);
}
void __wrap_renderer_sync_ecmds(uint32_t *ecmds) {
    if (on) TIMED(flush_out());
    __real_renderer_sync_ecmds(ecmds);
    if (ecmds == ex) unai_stale = 0;
}

/* ---------- memory ---------- */
static int alias_works(void) {   /* the cached alias of the arena, proven one word each way (as gl2nano does) */
#if defined(__arm__)
    volatile uint32_t *so = (volatile uint32_t *)VRAMMEM, *al = (volatile uint32_t *)(VRAMMEM + MM_GAME_GPU_ALIAS);
    uint32_t save = so[0], ok = 1;
    so[0] = 0x5aa51234u; __asm__ volatile("dsb sy\n mcr p15, 0, %0, c7, c6, 1\n dsb sy" :: "r"(al) : "memory");
    if (al[0] != 0x5aa51234u) ok = 0;
    al[0] = 0xc33c4321u; __asm__ volatile("mcr p15, 0, %0, c7, c14, 1\n dsb sy" :: "r"(al) : "memory");
    if (so[0] != 0xc33c4321u) ok = 0;
    so[0] = save; __asm__ volatile("dsb sy\n mcr p15, 0, %0, c7, c6, 1\n dsb sy" :: "r"(al) : "memory");
    return (int)ok;
#else
    return 0;
#endif
}
static int vram_alias = -1;
void *ps1gpu_vram(const struct nanoos_api *a) {
    if (vram_alias < 0) vram_alias = NGAME_API_TABLE(a) >= 28 && (a->flags & NGAME_API_MMU) && alias_works();
    return (void *)(uintptr_t)(VRAMMEM + (vram_alias ? MM_GAME_GPU_ALIAS : 0u));
}

/* ---------- start / stop ---------- */
static const char vs_src[] =
    "attribute vec4 aPos;\nattribute vec4 aCol;\nattribute vec2 aUV;\nuniform vec4 uA;\nuniform vec4 uB;\nvarying vec4 vCol;\nvarying vec2 vUV;\n"
    "void main(){ gl_Position = vec4(aPos.x * uA.x + aPos.y * uA.y + uB.x, aPos.x * uA.z + aPos.y * uA.w + uB.y, 0.0, 1.0); vCol = aCol; vUV = aUV; }\n";
static const char fs_src[] =
    "precision mediump float;\nuniform sampler2D uTex;\nvarying vec4 vCol;\nvarying vec2 vUV;\n"
    "void main(){ gl_FragColor = texture2D(uTex, vUV) * vCol * 2.0; }\n";
int ps1gpu_start(const struct nanoos_api *a, int mode) {
    if (ready) return 0;
    api = a;
    int rc = gl2_nano_open(&B, a, &C, progs, segment, sizeof segment / sizeof segment[0]);
    if (rc) { st[13] = 0x100u | (uint32_t)(rc & 0xff); return rc; }
    rc = gl2_nano_textures(&B, ARENA, GL2_TEXTURE_ARENA_BYTES);
    if (rc) { gl2_nano_close(&B); st[13] = 0x200u | (uint32_t)(rc & 0xff); return rc; }
    alias = vram_alias > 0 ? B.gpu_alias : 0;
    if (!alias) { gl2_nano_close(&B); st[13] = 0x400u; return -11; }   /* uncached vertex store / VRAM: unai */
    uint32_t vsh = glCreateShader(&C, GL_VERTEX_SHADER), fs = glCreateShader(&C, GL_FRAGMENT_SHADER);
    glShaderSource(&C, vsh, vs_src); glCompileShader(&C, vsh);
    glShaderSource(&C, fs, fs_src); glCompileShader(&C, fs);
    prog = glCreateProgram(&C); glAttachShader(&C, prog, vsh); glAttachShader(&C, prog, fs);
    glBindAttribLocation(&C, prog, 0, "aPos"); glBindAttribLocation(&C, prog, 1, "aCol"); glBindAttribLocation(&C, prog, 2, "aUV");
    glLinkProgram(&C, prog);
    if (!glGetShaderiv(&C, vsh, GL_COMPILE_STATUS) || !glGetShaderiv(&C, fs, GL_COMPILE_STATUS) || !glGetProgramiv(&C, prog, GL_LINK_STATUS)) {
        gl2_nano_close(&B); st[13] = 0x300u; return -10;
    }
    glUseProgram(&C, prog);
    loc_pos = 0; loc_col = 1; loc_uv = 2;
    loc_a = glGetUniformLocation(&C, prog, "uA"); loc_b = glGetUniformLocation(&C, prog, "uB");
    glUniform1i(&C, glGetUniformLocation(&C, prog, "uTex"), 0);
    glEnableVertexAttribArray(&C, 0); glEnableVertexAttribArray(&C, 1); glEnableVertexAttribArray(&C, 2);
    vs = (vtx_t *)CPU(VERTS);
    glVertexAttribPointer(&C, 0, 4, GL_SHORT, 0, sizeof(vtx_t), &vs[0].x);
    glVertexAttribPointer(&C, 1, 4, GL_UNSIGNED_BYTE, 1, sizeof(vtx_t), &vs[0].r);
    glVertexAttribPointer(&C, 2, 2, GL_SHORT, 1, sizeof(vtx_t), &vs[0].u);
    glEnable(&C, GL_BLEND);
    glBlendFunc(&C, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (unsigned i = 0; i < 512; ++i) { mxt[i] = spread(i) << 1; myt[i] = spread(i); }
#if PS1GPU_TEXWIN
    {   /* white cell 1023 */
        uint16_t *w = (uint16_t *)CPU(ATLAS) + ((TW_CELLS - 1u) << 12);
        for (unsigned i = 0; i < 4096; ++i) w[i] = 0xffffu;
        cache_clean(w, 8192);
    }
    tw_reset();
#endif
    if (!PS1GPU_TEXWIN) {   /* white block: slot 63, texels 0..31 */
        uint16_t *w = (uint16_t *)CPU(ATLAS) + slot_base(63);
        for (unsigned i = 0; i < 1024; ++i) w[i] = 0xffffu;
        cache_clean(w, 2048);
        if (PS1GPU_ATLAS2) { w = slot_ptr(NSLOT1 + 15); for (unsigned i = 0; i < 1024; ++i) w[i] = 0xffffu; cache_clean(w, 2048); }
    }
    memset(tc, 0, sizeof tc); memset(bk, 0, sizeof bk); solid.live = 0; bk_cur = -1; SS_CLR(); last_slot = -1; scene = 0; vn = nb = 0;
    unai_stale = 1; on = ready = 1; automode = mode == PS1GPU_AUTO;
    queue_ok = PS1GPU_QUEUE && NGAME_API_TABLE(a) >= 22 && a->mbx_queue_capacity && a->mbx_render_async && a->mbx_queue_capacity();
    st[55] = 0;
    st[43] = automode ? 1u : 2u;
    return 0;
}
void ps1gpu_stop(void) {
    if (!ready) return;
    if (on) scene_flush();
    on = ready = 0; unai_stale = 1;
    gl2_nano_close(&B);
}
int ps1gpu_active(void) { return ready; }

/* ---------- auto: the cheaper renderer, by measurement ---------- */
static void use(int gpu_on) {   /* at a frame boundary */
    if (gpu_on == on) return;
    if (on) { scene_flush(); on = 0; unai_stale = 1; return; }
    /* unai drew into VRAM without telling the texture cache: drop it */
    for (unsigned i = 0; i < NSLOT; ++i) tc[i].live = 0;
#if PS1GPU_TEXWIN
    tw_reset();
#endif
    bk[0].live = bk[1].live = 0; solid.live = 0;
    last_slot = -1; SS_CLR(); on = 1;
}
#define HIST 8u          /* home frames compared with a probe */
#define PROBE_WARM 2u    /* first probe frames not counted (texture cache, unai state) */
#define PROBE_RUN 6u     /* probe frames counted */
static uint32_t hist[HIST], hn, ema, ema_base, since, period = 30u, probe, probe_sum, probe_n, warm_d, warm_v;
#ifdef PS1GPU_AUTO_LOG   /* emulator tests only: the last 16 probe results (frame, flags|avg ms*10, home ms*10) */
uint32_t ps1gpu_autolog[48], ps1gpu_autolog_n;
static uint32_t alog_frame;
#define ALOG(fl, avg, home) do { uint32_t *e_ = &ps1gpu_autolog[(ps1gpu_autolog_n++ & 15u) * 3u]; e_[0] = alog_frame; e_[1] = (fl) | ((avg) / 100u & 0xffffffu); e_[2] = (home) / 100u; } while (0)
#else
#define ALOG(fl, avg, home) do { } while (0)
#endif
static int home_gpu = 1;
#ifndef PS1GPU_AUTO_TEST_DIV
#define PS1GPU_AUTO_TEST_DIV 0   /* emulator tests only: MBX frames count 1/N of their time (NanoEmu's MBX is slow) */
#endif
#ifndef PS1GPU_FLIP_TEST
#define PS1GPU_FLIP_TEST 0   /* test builds: swap renderers every N frames */
#endif
void ps1gpu_frame(void) {
    uint32_t r = rt; rt = 0;
#ifdef PS1GPU_AUTO_LOG
    ++alog_frame;
#endif
    if (on) { ++st[39]; st[64] += r; } else { ++st[66]; st[65] += r; }   /* render time per renderer (the Debug lines) */
    if (PS1GPU_AUTO_TEST_DIV && on) r /= PS1GPU_AUTO_TEST_DIV + !PS1GPU_AUTO_TEST_DIV;
    if (!ready || !automode) return;
    if (PS1GPU_FLIP_TEST) { if (++since >= PS1GPU_FLIP_TEST) { since = 0; use(!on); ++st[40]; } return; }
    if (probe) {   /* trying the other renderer */
#if PS1GPU_AUTO_WARM_DRAWS
        if (probe > PROBE_RUN) {   /* warming up: until WARM_DRAWS frames that drew (a game drawing every 2nd vblank
                                      into two buffers starts with both cold), at most 4x PROBE_WARM vblanks */
            if (r >= 300u) ++warm_d;
            if (++warm_v >= 4u * PROBE_WARM || warm_d >= PS1GPU_AUTO_WARM_DRAWS) probe = PROBE_RUN;
            return;
        }
#endif
        if (probe <= PROBE_RUN) { probe_sum += r; ++probe_n; }
        uint32_t home = 0; for (unsigned i = 0; i < HIST; ++i) home += hist[i];
        home /= HIST;
        /* hopeless already (far slower than home): stop early, the frames show. On the average of at
           least 2 counted frames, not one frame: a single slow frame (a texture eviction, the first
           picture into a cold buffer) used to end an MBX probe that would have won. */
        int lost = probe <= PROBE_RUN && probe_n >= 2u && probe_sum / probe_n > home * 4u + 8000u;
        if (--probe && !lost) return;
        uint32_t avg = probe_n ? probe_sum / probe_n : 0xffffffffu;
        if (home_gpu) { st[41] = avg; st[42] = home; } else { st[41] = home; st[42] = avg; }
        st[72] += (uint32_t)lost;
        st[73] = (uint32_t)lost | (uint32_t)(!lost && probe_n && avg + home / 16u + 200u < home) << 1 | (uint32_t)!home_gpu << 2;
        ALOG((uint32_t)home_gpu << 31 | (uint32_t)lost << 30 | (uint32_t)(!lost && probe_n && avg + home / 16u + 200u < home) << 29, avg, home);
        if (!lost && probe_n && avg + home / 16u + 200u < home) {   /* the other one is cheaper: it becomes home */
            home_gpu = !home_gpu; ++st[40]; period = 240u;
            for (unsigned i = 0; i < HIST; ++i) hist[i] = avg;
            ema = ema_base = avg;
        } else {
            use(home_gpu);
            if (period < 1920u) period *= 2u;   /* lost again: try less often */
        }
        since = 0;
        return;
    }
    hist[hn++ % HIST] = r;
    ema = ema ? ema - ema / 8u + r / 8u : r;
    if (++since == 30u) ema_base = ema;   /* settled since the last choice */
    /* a new screen (home cost up 1.5x or down 2x): the other renderer may now be cheaper, try it now */
    int jump = since > 30u && (ema > ema_base + ema_base / 2u + 1000u || ema + 1000u < ema_base / 2u);
    if (since >= period || jump) {
        if (jump) period = 240u;
        ema_base = ema; probe = PROBE_WARM + PROBE_RUN; probe_sum = probe_n = 0; warm_d = warm_v = 0; ++st[45];
        use(!home_gpu);
        return;
    }
}
void ps1gpu_stats(uint32_t out[PS1GPU_STATS]) {
    st[21] = alias != 0; st[46] = (uint32_t)home_gpu;
#if PS1GPU_CLIENT_ASYNC
    st[71] = gl2_client_async_stats[0] | (gl2_client_async_on ? 0x80000000u : 0u);
#endif
    memcpy(out, st, sizeof st);
}
