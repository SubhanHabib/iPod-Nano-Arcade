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
#define ATLAS   ((uint16_t *)0x09000000u)      /* 2048x2048 ARGB1555 */
#ifndef PS1GPU_ATLAS2
#define PS1GPU_ATLAS2 0       /* a second, 1024x1024 atlas: 15 more slots (and its own white block) */
#endif
#define ATLAS2  ((uint16_t *)0x09c00000u)      /* PS1GPU_ATLAS2: 1024x1024 ARGB1555, 2 MB */
#define VRAMMEM 0x09800000u                     /* PS1 VRAM (CPU only), 2 MB + 4 KB */
#define VERTS   ((void *)0x09b00000u)           /* scene vertex store (CPU only), 1 MB */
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
#define WHITE_U (7 * 256 + 16)
#define WHITE_V (7 * 256 + 16)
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
static void tex_invalidate(int x0, int y0, int x1, int y1) {   /* inclusive VRAM rect */
    if (solid.live && !(x1 < solid.x0 || x0 > solid.x1 || y1 < solid.y0 || y0 > solid.y1)) solid.live = 0;
    for (unsigned i = 0; i < 2; ++i) if (bk[i].live && !(x1 < bk[i].x0 || x0 > bk[i].x1 || y1 < bk[i].y0 || y0 > bk[i].y1)) bk[i].live = 0;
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
static void scene_flush(void);
/* slot for key, blocks covering u0..u1 x v0..v1 (0..255) converted; -1: none free */
static int tex_get(uint32_t k1, uint32_t k2, unsigned u0, unsigned u1, unsigned v0, unsigned v1) {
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
static uint32_t clear_argb;
static uint16_t clear_vram;               /* the clear colour as a VRAM pixel */
static int ax0, ay0, ax1, ay1;            /* its draw area (inclusive) */
static int dx0, dy0, dx1, dy1;            /* drawn bbox (inclusive), dx0 > dx1: none */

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
static void gpu_fault(int rc) {
    st[13] = (uint32_t)rc; ++st[10];
    if (B.fault) gl2_nano_recover(&B);
    scene = 0; vn = nb = 0; SS_CLR();
    on = 0; ready = 0; unai_stale = 1;   /* unai from now on */
    bk[0].live = bk[1].live = 0; solid.live = 0;
}
static void push_quad_raw(int r0, int c0, int r1, int c1, int u0, int v0, int u1, int v1, uint8_t r, uint8_t g, uint8_t b, uint8_t a, unsigned blend);
static int scene_open(int clear, uint32_t argb) {
    area_of_regs(&ax0, &ay0, &ax1, &ay1);
    scene = 1; ++serial; ++st[2]; dx0 = 1; dx1 = 0; dy0 = 1; dy1 = 0;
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
    } else if (!clear) {   /* start from what VRAM holds: the area as a 512x512 texture, one opaque quad */
        uint32_t t0 = api->usec();
        if (PS1GPU_BG_KEEP) { bk_cur = bk[0].used <= bk[1].used ? 0 : 1; bk[bk_cur].x0 = ax0; bk[bk_cur].y0 = ay0; bk[bk_cur].x1 = ax1; bk[bk_cur].y1 = ay1; bk[bk_cur].live = 1; bk[bk_cur].used = ++bk_serial; }
        const uint16_t *vram = gpu.vram; uint16_t *bg = CPU(bk_cur > 0 ? BGTEX2 : BGTEX);
        int w = ax1 - ax0 + 1, h = ay1 - ay0 + 1;
        const int vp = (int)vram_pitch();
        for (int y = 0; y < h; ++y) {
            const uint16_t *row = vram + (ay0 + y) * vp;
            uint32_t my = myt[y];
            for (int x = 0; x < w; ++x) {
                uint32_t p = row[(ax0 + x) & 1023];
                bg[mxt[x] | my] = (uint16_t)(0x8000u | ((p & 31u) << 10) | (p & 0x3e0u) | ((p >> 10) & 31u));
            }
        }
        cache_clean(bg, ((mxt[w - 1] | myt[h - 1]) + 1u) * 2u);   /* Morton order: (w-1, h-1) is the last texel used */
        cur_tex = 1 + (bk_cur > 0);
        /* bg texel (x, y) = VRAM (ax0 + x, ay0 + y); push_quad_raw UVs are in 1/2048 units: x * 4 */
        push_quad_raw(0, 0, w, h, 0, 0, w * 4, h * 4, 128, 128, 128, 128, BL_ALPHA);
        ++st[3]; st[8] += api->usec() - t0;
    }
    cur_tex = 0;
    return 0;
}
/* render one tile and write the drawn part back. tr: transposed (target rows = PS1 x, columns = PS1 y),
   else rows = PS1 y, columns = PS1 x. r0/c0: first row/column in area coords, th x tw: tile size */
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
    unsigned blend = 99, tex = 99;
    for (unsigned i = 0; i < nb; ++i) {
        const batch_t *k = &bt[i];
        if (k->x1 < tx0 || k->x0 > tx1 + 1 || k->y1 < ty0 || k->y0 > ty1 + 1) continue;   /* not in this tile */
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
        glDrawArrays(&C, GL_TRIANGLES, (int)k->first, (int)k->count);
        ++st[1];
    }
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
        for (int x = x0; x <= x1; ++x) {
            const uint32_t *src = T + (unsigned)(x - tx0) * tw + (unsigned)(y0 - ty0);
            cache_invalidate(src, (unsigned)(y1 - y0 + 1) * 4u);
            uint16_t *d = vram + (ay0 + y0) * vp + ax0 + x;
            for (int y = y0; y <= y1; ++y, d += vp) {
                uint32_t v = *src++;
                *d = (uint16_t)(((v >> 19) & 31u) | ((v >> 6) & 0x3e0u) | ((v << 7) & 0x7c00u));
            }
        }
    } else {
        for (int y = y0; y <= y1; ++y) {
            const uint32_t *src = T + (unsigned)(y - ty0) * tw + (unsigned)(x0 - tx0);
            cache_invalidate(src, (unsigned)(x1 - x0 + 1) * 4u);
            uint16_t *d = vram + (ay0 + y) * vp + ax0 + x0;
            for (int x = x0; x <= x1; ++x) {
                uint32_t v = *src++;
                *d++ = (uint16_t)(((v >> 19) & 31u) | ((v >> 6) & 0x3e0u) | ((v << 7) & 0x7c00u));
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
static int render_tile(int tr, unsigned r0, unsigned c0, unsigned th, unsigned tw) {   /* draw, wait, write back */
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
    if (dx0 > dx1 || dy0 > dy1) { vn = nb = 0; return; }
    if (!nb) {   /* only the clearing fill: no GPU pass, fill VRAM on the CPU */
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
                ++st[38]; rc = render_tile(tr, rbase + r, cbase + c, th, tw);
            }
            if (rc) { gpu_fault(rc); return; }
        }
done:
    vn = nb = 0;
    int keep = PS1GPU_BG_KEEP && bk_cur >= 0 && bk[bk_cur].live;
    tex_invalidate(dx0, dy0, dx1, dy1);
    if (keep) {   /* the write-back kept it current: the MBX reads it next */
        bk[bk_cur].live = 1;
        cache_clean(bk_tex(bk_cur), ((mxt[ax1 - ax0] | myt[ay1 - ay0]) + 1u) * 2u);
    }
}
static inline void grow(int x0, int y0, int x1, int y1) {   /* VRAM rect drawn, clipped to the area */
    if (x0 < ax0) x0 = ax0; if (y0 < ay0) y0 = ay0; if (x1 > ax1) x1 = ax1; if (y1 > ay1) y1 = ay1;
    if (x0 > x1 || y0 > y1) return;
    if (dx0 > dx1) { dx0 = x0; dy0 = y0; dx1 = x1; dy1 = y1; return; }
    if (x0 < dx0) dx0 = x0; if (y0 < dy0) dy0 = y0; if (x1 > dx1) dx1 = x1; if (y1 > dy1) dy1 = y1;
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
/* one pass of a polygon: n = 3 or 4 vertices (quad: 0 1 2, 1 3 2) */
static void emit_poly(const pv_t *p, unsigned n, int slot, unsigned blend, unsigned cmul, unsigned cdiv, uint8_t alpha, int raw) {
    unsigned bu, bv, sc = 1;   /* sc: 1/2048 units per texel of the atlas used */
    if (slot >= NSLOT1) { cur_tex = 3; sc = 2; bu = (unsigned)((slot - NSLOT1) & 3) * 256u; bv = (unsigned)((slot - NSLOT1) >> 2) * 256u; }
    else if (slot >= 0) { cur_tex = 0; bu = (unsigned)(slot & 7) * 256u; bv = (unsigned)(slot >> 3) * 256u; }
    else if (cur_tex == 3) { sc = 2; bu = bv = WHITE2 / 2; }   /* untextured: either atlas's white, no batch break */
    else { bu = WHITE_U; bv = WHITE_V; }
    static const uint8_t order[2][3] = { { 0, 1, 2 }, { 1, 3, 2 } };
    for (unsigned t = 0; t < (n == 4 ? 2u : 1u); ++t) {
        const pv_t *a = &p[order[t][0]], *b = &p[order[t][1]], *c = &p[order[t][2]];
        int minx = a->x, maxx = a->x, miny = a->y, maxy = a->y;
        if (b->x < minx) minx = b->x; if (b->x > maxx) maxx = b->x; if (c->x < minx) minx = c->x; if (c->x > maxx) maxx = c->x;
        if (b->y < miny) miny = b->y; if (b->y > maxy) maxy = b->y; if (c->y < miny) miny = c->y; if (c->y > maxy) maxy = c->y;
        if (maxx - minx > 1023 || maxy - miny > 511) continue;   /* the PS1 GPU skips these */
        grow(minx, miny, maxx - 1, maxy - 1);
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

/* 0: drawn (or nothing to draw); 1: the CPU must draw this command */
static int gpu_cmd(const uint32_t *l, unsigned cmd) {
    if (ex[6] & 3u) { ++st[16]; return 1; }
    if (!area_ok()) { ++st[15]; return 1; }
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
        if (textured && (u + w > 256u || v + h > 256u)) return 1;   /* wraps inside the page: CPU */
        if (ex[1] & 0x3000u) return 1;                                 /* flipped sprites: CPU */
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
            if ((cmd == 0xe3 || cmd == 0xe4) && w != ex_regs[cmd & 7]) scene_flush();   /* new draw area: new scene */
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
void __wrap_renderer_flush_queues(void) { if (on) TIMED(scene_flush()); __real_renderer_flush_queues(); }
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
    if (on) TIMED(scene_flush());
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
    {   /* white block: slot 63, texels 0..31 */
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
    bk[0].live = bk[1].live = 0; solid.live = 0;
    last_slot = -1; SS_CLR(); on = 1;
}
#define HIST 8u          /* home frames compared with a probe */
#define PROBE_WARM 2u    /* first probe frames not counted (texture cache, unai state) */
#define PROBE_RUN 6u     /* probe frames counted */
static uint32_t hist[HIST], hn, ema, ema_base, since, period = 30u, probe, probe_sum, probe_n;
static int home_gpu = 1;
#ifndef PS1GPU_FLIP_TEST
#define PS1GPU_FLIP_TEST 0   /* test builds: swap renderers every N frames */
#endif
void ps1gpu_frame(void) {
    uint32_t r = rt; rt = 0;
    if (on) ++st[39];
    if (!ready || !automode) return;
    if (PS1GPU_FLIP_TEST) { if (++since >= PS1GPU_FLIP_TEST) { since = 0; use(!on); ++st[40]; } return; }
    if (probe) {   /* trying the other renderer */
        if (probe <= PROBE_RUN) { probe_sum += r; ++probe_n; }
        uint32_t home = 0; for (unsigned i = 0; i < HIST; ++i) home += hist[i];
        home /= HIST;
        /* hopeless already (far slower than home): stop early, the frames show */
        int lost = probe <= PROBE_RUN && r > home * 4u + 8000u;
        if (--probe && !lost) return;
        uint32_t avg = probe_n ? probe_sum / probe_n : 0xffffffffu;
        if (home_gpu) { st[41] = avg; st[42] = home; } else { st[41] = home; st[42] = avg; }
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
        ema_base = ema; probe = PROBE_WARM + PROBE_RUN; probe_sum = probe_n = 0; ++st[45];
        use(!home_gpu);
        return;
    }
}
void ps1gpu_stats(uint32_t out[PS1GPU_STATS]) { st[21] = alias != 0; st[46] = (uint32_t)home_gpu; memcpy(out, st, sizeof st); }
