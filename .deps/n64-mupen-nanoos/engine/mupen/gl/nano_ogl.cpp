/* NanoOS N64: gles2n64 drawing on the MBX through the NanoOS GLES2 runtime.
 *
 * Takes the place of OpenGL.cpp, ShaderCombiner.cpp and gles2N64.cpp of
 * mupen64plus-video-gles2n64 (GPL-2.0, as is this file). The display-list
 * interpreter (gSP/gDP/F3D*, texture cache) is upstream; this file draws.
 *
 * The MBX runtime runs one fixed-function style pass per draw, so the N64
 * colour combiner is folded on the CPU: every channel becomes k*T + c per
 * vertex (T: the texel), and the draw uses one of four small programs:
 * vColor, T*vColor, (T.rgb*vColor.rgb, vColor.a), (vColor.rgb, T.a*vColor.a).
 * No fog, no alpha test (approximated by blending), no noise.
 *
 * The frame is rendered into the landscape window surface at logical
 * (0,0)-(320,240), ended synchronously at VI time and copied into the app's
 * RGB565 picture, so the app's own presentation, controls and HUD are kept. */
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include "OpenGL.h"
#include "Config.h"
#include "N64.h"
#include "RSP.h"
#include "VI.h"
#include "gDP.h"
#include "gSP.h"
#include "GBI.h"
#include "Textures.h"
#include "ShaderCombiner.h"

extern "C" {
#include "EGL/egl.h"
#include "gl2std.h"
#include "gl2_egl.h"
extern uint32_t (*n64_usec)(void);
extern uint32_t n64_us_rdp;
extern unsigned n64_pictures;
extern uint16_t *n64_picture;
extern uint8_t n64_picture_cm, n64_picture_cm_ok;
extern uint32_t *(*n64_out_fb)(void);
extern uint32_t *n64_out_done;
extern unsigned nano_gl_fs[4];
static unsigned nano_gl_swaps;   /* frames ended (or started rendering) at a swap */
extern unsigned n64_ram_bytes;
extern uintptr_t n64_gpu_alias;
}
extern "C" { int nano_gl_skip_offscreen = 1;   /* skip drawing to buffers the VI never showed */
/* alias readback: [0] 0 untried, 1 on, 2 off (mismatches), 3 off (no alias), 4 off (recoveries), 5 off (build); [1] mismatches */
unsigned nano_gl_alias[2]; }

/* ---------------- what the upstream objects link against ---------------- */
u32 last_good_ucode = (u32)-1;
void (*CheckInterrupts)(void);
static void no_check_interrupts(void) {}
void (*renderCallback)(int) = NULL;
GLInfo OGL;
Config config;
void __indexmap_init();
void __indexmap_clear();

void Config_LoadConfig()
{
    memset(&config, 0, sizeof config);
    config.version = 2;
    config.window.width = config.window.refwidth = 320;
    config.window.height = config.window.refheight = 240;
    config.framebuffer.enable = 0;
    config.framebuffer.xpos = 0; config.framebuffer.ypos = 0;
    config.framebuffer.width = 320; config.framebuffer.height = 240;
    config.video.force = 0; config.video.width = 320; config.video.height = 240;
    config.texture.maxAnisotropy = 0; config.texture.enableMipmap = 0;
    config.texture.forceBilinear = 0; config.texture.sai2x = 0;
    config.texture.useIA = 0; config.texture.fastCRC = 1; config.texture.pow2 = 1;
    config.updateMode = SCREEN_UPDATE_AT_VI_UPDATE;
    config.ignoreOffscreenRendering = nano_gl_skip_offscreen;
    config.enableFog = 0; config.enablePrimZ = 1; config.enableLighting = 1;
    config.enableAlphaTest = 0; config.enableClipping = 1; config.enableFaceCulling = 1;
    config.enableNoise = 0; config.tribufferOpt = 1;
    config.autoFrameSkip = 0; config.targetFPS = 20; config.frameRenderRate = 1;
}

void Config_LoadRomConfig(unsigned char *header)
{
    for (int i = 0; i < 20; i++) config.romName[i] = header[0x20 + i];
    config.romName[20] = 0;
    for (int n = 19; n >= 0 && config.romName[n] == ' '; --n) config.romName[n] = 0;
    switch (header[0x3e]) {
    case 0x44: case 0x46: case 0x49: case 0x50: case 0x53: case 0x55: case 0x58: case 0x59:
        config.romPAL = true; break;
    default: config.romPAL = false; break;
    }
}

/* ---------------- GL objects and a small state cache ---------------- */
#ifndef N64_GPU_COMBINE
#define N64_GPU_COMBINE 0
#endif
/* N64_GPU_COMBINE: two more programs for combiners whose fold k*T + c has both a texture and a
 * constant part in RGB (the CPU fold approximates those). The MBX's combiner stage reads one
 * vertex colour P and the texture T (X1*Y1 + X2*Y2, alpha-replicate on Y), so with one colour
 * varying it is exact when one of k or c is grey (the same in r, g, b):
 *   P_TG  rgb = T.rgb * P.rgb + P.aaa   (k in P.rgb, grey c in P.a)
 *   P_TK  rgb = T.rgb * P.aaa + P.rgb   (grey k in P.a, c in P.rgb)
 * and the alpha is T.a (alpha k 1, c 0, or alpha unused). Everything else keeps the fold. */
enum { P_C, P_TC, P_TRGB, P_TA, P_TG, P_TK, P_N };
static GLuint prog[P_N];
static int prog_ok[P_N];
static GLint prog_sampler[P_N], prog_unit[P_N];   /* uTex location and the unit it is set to */
static int gl_ready;
static EGLDisplay dpy;
static EGLSurface sfc;
static EGLContext ctx;
static void *npot_scratch;

#ifndef N64_FOLD_MEMO
#define N64_FOLD_MEMO 1   /* fold_n keeps its per-draw input table while prim/env/lod are unchanged */
#endif
#ifndef N64_NV_NATIVE
#define N64_NV_NATIVE 0
#endif
#if N64_NV_NATIVE
/* the runtime's native vertex word order (position, colour, UV0): with GL2_INTERLEAVED_COPY
 * the runtime copies 7 words a vertex instead of converting each component */
struct NV { float x, y, z, w; uint8_t c[4]; float u, v; };   /* 28 bytes */
#else
struct NV { float x, y, z, w, u, v; uint8_t c[4]; };   /* 28 bytes */
#endif
static NV nv[VERTBUFF_SIZE + 4];
static GLubyte nidx[ELEMBUFF_SIZE];
static uint16_t stamp[VERTBUFF_SIZE];
static uint8_t remap[VERTBUFF_SIZE];
static uint16_t stamp_gen;

static struct {
    int prog, blend, sf, df, dtest, dfunc, dmask, cull, cullmode;
    int vp[4];
    const void *arr;
} gs;

static unsigned frame_draws;      /* draws since the GL frame began */
static uint32_t *direct_target;   /* this frame's window target, when found */
static int tgt_kind;              /* 0 qbuf(0), 1 lcd_back: tried first */
static uint32_t *qbuf0(void);
static uint32_t *(*lcd_back_fn)(void);
static inline int px_match(uint32_t v, const uint8_t *p)
{
    return (uint8_t)(v >> 16) == p[0] && (uint8_t)(v >> 8) == p[1] && (uint8_t)v == p[2];
}
unsigned nano_gl_frames, nano_gl_draws, nano_gl_tris, nano_gl_soft;
/* geometry diag: [0] max near-crossing tris (some z < -w) in a frame, [1] max with some w <= 0,
 * [2] max tris in a frame, [3] near-crossing total, [4] non-finite vertices, [5] max draws in a frame,
 * [6..7] this frame's near / w counts (the app resets 0..5 after each report) */
extern "C" { unsigned nano_gl_geo[10]; }
/* combiner diag (draws): [0] untextured [1] textured, exact fold [2] rgb mixed k*T+c [3] alpha mixed
 * [4] rgb mixed with c grey [5] rgb mixed with k grey [6] rgb reads texel alpha (taken as 1) [7] 2-cycle
 * [8] drawn exactly by P_TG/P_TK (N64_GPU_COMBINE) [9] bit per program with a native combiner plan */
extern "C" { unsigned nano_gl_cmb[10]; }
#define nano_gl_cmb_native nano_gl_cmb[9]
static unsigned geo_tris;
static unsigned last_key[10]; static int last_kind;   /* merge diag: 1 after a triangle draw, 0 after anything else */
/* start-up check: clear readback, qbuf(0)[0], lcd_back[0], EGL frames/soft/fault, last rc/site, GL error */
uint32_t nano_gl_diag[9];
unsigned nano_gl_probe[8];   /* 0 tex uploads, 1 failed, 2 err<<16|fmt, 3 w<<16|h, 4 type, 5 textured draws, 6 untextured tri draws, 7 untextured texrects */
/* where GL-path RDP time goes: state/texture update, draw calls (glDrawElements), us totals */
/* Non-zero once the GL path is judged broken (1 readback fails, 2 GPU faults keep recurring,
 * 3 test hook); nano_mupen.c then switches the game to the software RDP for good. */
int nano_gl_failed;
static unsigned bad_frames, rec_base, rec_frame, bad_since;
static unsigned good_frames;
#ifndef N64_NEVER_SOFT
#define N64_NEVER_SOFT 1   /* GPU recoveries never switch to soft RDP (see the Makefile) */
#endif
extern "C" { unsigned nano_gl_failtm[4]; void (*n64_mbx_timings)(uint32_t out[12]); }
extern "C" uint32_t gl2_egl_recoveries(void);
unsigned nano_gl_us_state, nano_gl_us_draw, nano_gl_tex_loads, nano_gl_us_wait, nano_gl_us_copy;
unsigned nano_gl_us_vtx, nano_gl_us_fold;   /* triangle draws: vertex gather/clip, fold+program+state calls (Debug line 3 vx/fd) */
unsigned nano_gl_tex_switch, nano_gl_tex_calls;   /* texture switches, and the bind/parameter GL calls they made */
unsigned nano_gl_us_tu, nano_gl_us_up;   /* in the state time: TextureCache_Update, and its glTexImage2D calls */
unsigned nano_gl_wait_max;   /* longest frame-end wait (us); the app resets it each second */
extern "C" int gl2_egl_last_rc, gl2_egl_last_site;
extern "C" int gl2_nano_dbg[4];
/* readback failures: total, frame of first, GL error, EGL recoveries since open, last EGL rc/site, GPU wait us at last timeout, longest bad run */
unsigned nano_gl_bad[8];

static void use_prog(int p, int unit)
{
    if (gs.prog != p) { glUseProgram(prog[p]); gs.prog = p; }
    if (p != P_C && prog_unit[p] != unit && prog_sampler[p] >= 0) { glUniform1i(prog_sampler[p], unit); prog_unit[p] = unit; }
}
static void set_blend(int on, int sf, int df)
{
    if (gs.blend != on) { if (on) glEnable(GL_BLEND); else glDisable(GL_BLEND); gs.blend = on; }
    if (on && (gs.sf != sf || gs.df != df)) { glBlendFunc(sf, df); gs.sf = sf; gs.df = df; }
}
static void set_depth(int test, int func, int mask)
{
    if (gs.dtest != test) { if (test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); gs.dtest = test; }
    if (test && gs.dfunc != func) { glDepthFunc(func); gs.dfunc = func; }
    if (gs.dmask != mask) { glDepthMask(mask ? GL_TRUE : GL_FALSE); gs.dmask = mask; }
}
static void set_cull(int on, int mode)
{
    if (gs.cull != on) { if (on) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); gs.cull = on; }
    if (on && gs.cullmode != mode) { glCullFace(mode); gs.cullmode = mode; }
}
static void set_viewport(int x, int y, int w, int h)
{
    /* The runtime will not begin a frame whose viewport is empty or larger than the target
     * (432x240 landscape); that faulted every frame and dropped the game to the soft RDP. */
    if (w < 1) w = 1; else if (w > 432) w = 432;
    if (h < 1) h = 1; else if (h > 240) h = 240;
    if (gs.vp[0] != x || gs.vp[1] != y || gs.vp[2] != w || gs.vp[3] != h) {
        glViewport(x, y, w, h);
        gs.vp[0] = x; gs.vp[1] = y; gs.vp[2] = w; gs.vp[3] = h;
    }
}
static void set_arrays(const NV *v)
{
    if (gs.arr == v) return;
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(NV), &v->x);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(NV), &v->c[0]);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(NV), &v->u);
    gs.arr = v;
}
/* N64_KEEP_ARRAYS: glVertexAttribPointer only records the pointer (the runtime reads client
 * arrays at the draw), so the three calls are skipped while the array stays the same.
 * 0 = re-set them before every draw (as before). */
#if N64_CLIENT_ASYNC
extern "C" uint32_t gl2_client_async_on;   /* gl2api.c GL2_CLIENT_ASYNC */
#endif
#ifndef N64_KEEP_ARRAYS
#define N64_KEEP_ARRAYS 1
#endif
#if N64_KEEP_ARRAYS
#define ARR_FORGET() ((void)0)
#else
#define ARR_FORGET() (gs.arr = 0)
#endif
static void gs_forget(void)
{
    gs.prog = gs.blend = gs.sf = gs.df = gs.dtest = gs.dfunc = gs.dmask = gs.cull = gs.cullmode = -1;
    gs.vp[0] = gs.vp[1] = gs.vp[2] = gs.vp[3] = -1;
    gs.arr = 0;
}

/* ---------------- combiner ---------------- */
static const u8 saRGBx[16] = { COMBINED, TEXEL0, TEXEL1, PRIMITIVE, SHADE, ENVIRONMENT, ONE, NOISE,
                               ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO };
static const u8 sbRGBx[16] = { COMBINED, TEXEL0, TEXEL1, PRIMITIVE, SHADE, ENVIRONMENT, CENTER, K4,
                               ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO };
static const u8 mRGBx[32] = { COMBINED, TEXEL0, TEXEL1, PRIMITIVE, SHADE, ENVIRONMENT, SCALE, COMBINED_ALPHA,
                              TEXEL0_ALPHA, TEXEL1_ALPHA, PRIMITIVE_ALPHA, SHADE_ALPHA, ENV_ALPHA, LOD_FRACTION, PRIM_LOD_FRAC, K5,
                              ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO, ZERO };
static const u8 aRGBx[8] = { COMBINED, TEXEL0, TEXEL1, PRIMITIVE, SHADE, ENVIRONMENT, ONE, ZERO };
static const u8 sabAx[8] = { COMBINED, TEXEL0_ALPHA, TEXEL1_ALPHA, PRIMITIVE_ALPHA, SHADE_ALPHA, ENV_ALPHA, ONE, ZERO };
static const u8 mAx[8] = { LOD_FRACTION, TEXEL0_ALPHA, TEXEL1_ALPHA, PRIMITIVE_ALPHA, SHADE_ALPHA, ENV_ALPHA, PRIM_LOD_FRAC, ZERO };

static u8 dec[4][4];
static int dec_cycles;          /* 1 or 2 */
static int tex_tile;            /* -1 none, else tile 0/1 sampled on unit tex_tile */
static u64 dec_mux;
static u32 dec_cycle = 99;

static int is_t0(u8 s) { return s == TEXEL0 || s == TEXEL0_ALPHA; }
static int is_t1(u8 s) { return s == TEXEL1 || s == TEXEL1_ALPHA; }

static void decode_combiner(void)
{
    u32 cyc = gDP.otherMode.cycleType;
    if (cyc == dec_cycle && gDP.combine.mux == dec_mux) return;
    dec_cycle = cyc; dec_mux = gDP.combine.mux;
    memset(dec, ZERO, sizeof dec);
    if (cyc == G_CYC_COPY) {
        dec[0][3] = TEXEL0; dec[1][3] = TEXEL0_ALPHA; dec_cycles = 1;
    } else if (cyc == G_CYC_FILL) {
        dec[0][3] = SHADE; dec[1][3] = SHADE_ALPHA; dec_cycles = 1;
    } else {
        const gDPCombine &c = gDP.combine;
        dec[0][0] = saRGBx[c.saRGB0]; dec[0][1] = sbRGBx[c.sbRGB0]; dec[0][2] = mRGBx[c.mRGB0]; dec[0][3] = aRGBx[c.aRGB0];
        dec[1][0] = sabAx[c.saA0]; dec[1][1] = sabAx[c.sbA0]; dec[1][2] = mAx[c.mA0]; dec[1][3] = sabAx[c.aA0];
        dec_cycles = cyc == G_CYC_2CYCLE ? 2 : 1;
        if (dec_cycles == 2) {
            dec[2][0] = saRGBx[c.saRGB1]; dec[2][1] = sbRGBx[c.sbRGB1]; dec[2][2] = mRGBx[c.mRGB1]; dec[2][3] = aRGBx[c.aRGB1];
            dec[3][0] = sabAx[c.saA1]; dec[3][1] = sabAx[c.sbA1]; dec[3][2] = mAx[c.mA1]; dec[3][3] = sabAx[c.aA1];
            /* as upstream: texel 0/1 are swapped in the second cycle */
            for (int i = 2; i < 4; ++i) for (int j = 0; j < 4; ++j) {
                u8 &s = dec[i][j];
                if (s == TEXEL0) s = TEXEL1; else if (s == TEXEL1) s = TEXEL0;
                else if (s == TEXEL0_ALPHA) s = TEXEL1_ALPHA; else if (s == TEXEL1_ALPHA) s = TEXEL0_ALPHA;
            }
        }
        for (int j = 0; j < 4; ++j) {   /* the combiner starts from zero */
            if (dec[0][j] == COMBINED || dec[0][j] == COMBINED_ALPHA) dec[0][j] = ZERO;
            if (dec[1][j] == COMBINED || dec[1][j] == COMBINED_ALPHA) dec[1][j] = ZERO;
        }
    }
    for (int i = 0; i < 4; ++i) if (dec[i][2] == ZERO) dec[i][0] = dec[i][1] = ZERO;
    /* the first cycle only matters if the second reads it */
    int first = 1;
    if (dec_cycles == 2) {
        first = 0;
        for (int i = 2; i < 4; ++i) for (int j = 0; j < 4; ++j)
            if (dec[i][j] == COMBINED || dec[i][j] == COMBINED_ALPHA) first = 1;
    }
    int t0 = 0, t1 = 0;
    for (int i = first ? 0 : 2; i < dec_cycles * 2; ++i) for (int j = 0; j < 4; ++j) {
        t0 |= is_t0(dec[i][j]); t1 |= is_t1(dec[i][j]);
    }
    tex_tile = t0 ? 0 : t1 ? 1 : -1;
}

struct LF { float k, c; };
static inline LF lf_sub(LF a, LF b) { LF r = { a.k - b.k, a.c - b.c }; return r; }
static inline LF lf_add(LF a, LF b) { LF r = { a.k + b.k, a.c + b.c }; return r; }
static inline LF lf_mul(LF a, LF b) { LF r = { a.k * b.k + a.k * b.c + a.c * b.k, a.c * b.c }; return r; }  /* T*T ~ T */

static float prim_c[4], env_c[4], prim_lod;
static inline LF cst(float c) { LF r = { 0, c }; return r; }

static LF in_rgb(u8 s, int ch, const float *shade, const LF *crgb, LF ca)
{
    static const LF T = { 1, 0 };
    switch (s) {
    case COMBINED: return crgb[ch];
    case TEXEL0: case TEXEL1: return T;
    case PRIMITIVE: return cst(prim_c[ch]);
    case SHADE: return cst(shade[ch]);
    case ENVIRONMENT: return cst(env_c[ch]);
    case COMBINED_ALPHA: return cst(ca.c + ca.k);     /* texel alpha taken as 1 */
    case TEXEL0_ALPHA: case TEXEL1_ALPHA: return cst(1);
    case PRIMITIVE_ALPHA: return cst(prim_c[3]);
    case SHADE_ALPHA: return cst(shade[3]);
    case ENV_ALPHA: return cst(env_c[3]);
    case PRIM_LOD_FRAC: return cst(prim_lod);
    case ONE: return cst(1);
    default: return cst(0);
    }
}
static LF in_a(u8 s, const float *shade, LF ca)
{
    static const LF T = { 1, 0 };
    switch (s) {
    case COMBINED: case COMBINED_ALPHA: return ca;
    case TEXEL0_ALPHA: case TEXEL1_ALPHA: return T;
    case PRIMITIVE_ALPHA: return cst(prim_c[3]);
    case SHADE_ALPHA: return cst(shade[3]);
    case ENV_ALPHA: return cst(env_c[3]);
    case PRIM_LOD_FRAC: return cst(prim_lod);
    case ONE: return cst(1);
    default: return cst(0);
    }
}
/* k[4], c[4]: the vertex colour as k*T + c, per channel */
static void fold(const float *shade, float *k, float *c)
{
    LF rgb[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } }, a = { 0, 0 };
    LF crgb[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } }, ca = { 0, 0 };
    for (int cy = 0; cy < dec_cycles; ++cy) {
        const u8 *dr = dec[cy * 2], *da = dec[cy * 2 + 1];
        for (int ch = 0; ch < 3; ++ch)
            rgb[ch] = lf_add(lf_mul(lf_sub(in_rgb(dr[0], ch, shade, crgb, ca), in_rgb(dr[1], ch, shade, crgb, ca)),
                                    in_rgb(dr[2], ch, shade, crgb, ca)), in_rgb(dr[3], ch, shade, crgb, ca));
        a = lf_add(lf_mul(lf_sub(in_a(da[0], shade, ca), in_a(da[1], shade, ca)), in_a(da[2], shade, ca)), in_a(da[3], shade, ca));
        crgb[0] = rgb[0]; crgb[1] = rgb[1]; crgb[2] = rgb[2]; ca = a;
    }
    for (int ch = 0; ch < 3; ++ch) { k[ch] = rgb[ch].k; c[ch] = rgb[ch].c; }
    k[3] = a.k; c[3] = a.c;
}
static inline uint8_t u8c(float f)
{
    if (!(f > 0.0f)) return 0;
    if (f >= 1.0f) return 255;
    return (uint8_t)(f * 255.0f + 0.5f);
}

/* Fold n vertex colours (shade: 4 floats each, stride in floats) into out[].c
 * and pick the program. Returns the program index. */
static float fk[VERTBUFF_SIZE + 4][4], fc[VERTBUFF_SIZE + 4][4];
static int tri_blend, tri_sf, tri_df, tri_dtest, tri_dfunc, tri_dmask, tri_cull, tri_cullmode, tri_skip;
/* fold() for n vertices into fk/fc, same arithmetic: the inputs that do not depend on the
 * vertex are looked up once per draw instead of through in_rgb/in_a's switches (up to 32
 * calls a vertex), and a vertex whose shade equals the one before reuses its result. */
static void fold_n(const float *shade, int stride, int n)
{
    static const float zero4[4] = { 0, 0, 0, 0 };
    static const LF zero3[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };
#if N64_FOLD_MEMO
    /* The table only depends on prim/env/lod (the shade and combined entries are rewritten
     * below before each use), so it is rebuilt only when those change. */
    static LF R[ZERO + 1][3], A[ZERO + 1];
    static float key[9]; static int key_ok;
    const float now[9] = { prim_c[0], prim_c[1], prim_c[2], prim_c[3], env_c[0], env_c[1], env_c[2], env_c[3], prim_lod };
    if (!key_ok || memcmp(key, now, sizeof now)) {
        memcpy(key, now, sizeof now); key_ok = 1;
#else
    LF R[ZERO + 1][3], A[ZERO + 1];
    {
#endif
    for (int s = 0; s <= ZERO; ++s) {
        for (int ch = 0; ch < 3; ++ch) R[s][ch] = in_rgb((u8)s, ch, zero4, zero3, zero3[0]);
        A[s] = in_a((u8)s, zero4, zero3[0]);
    }
    }
    const float *prev = 0;
    for (int i = 0; i < n; ++i) {
        const float *sh = shade + i * stride;
        if (prev && !memcmp(sh, prev, 4 * sizeof(float))) {
            for (int ch = 0; ch < 4; ++ch) { fk[i][ch] = fk[i - 1][ch]; fc[i][ch] = fc[i - 1][ch]; }
            continue;
        }
        prev = sh;
        for (int ch = 0; ch < 3; ++ch) { R[SHADE][ch] = cst(sh[ch]); R[SHADE_ALPHA][ch] = cst(sh[3]); }
        A[SHADE_ALPHA] = cst(sh[3]);
        LF rgb[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } }, a = { 0, 0 };
        LF crgb[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } }, ca = { 0, 0 };
        for (int cy = 0; cy < dec_cycles; ++cy) {
            const u8 *dr = dec[cy * 2], *da = dec[cy * 2 + 1];
            for (int ch = 0; ch < 3; ++ch) { R[COMBINED][ch] = crgb[ch]; R[COMBINED_ALPHA][ch] = cst(ca.c + ca.k); }
            A[COMBINED] = A[COMBINED_ALPHA] = ca;
            for (int ch = 0; ch < 3; ++ch)
                rgb[ch] = lf_add(lf_mul(lf_sub(R[dr[0]][ch], R[dr[1]][ch]), R[dr[2]][ch]), R[dr[3]][ch]);
            a = lf_add(lf_mul(lf_sub(A[da[0]], A[da[1]]), A[da[2]]), A[da[3]]);
            crgb[0] = rgb[0]; crgb[1] = rgb[1]; crgb[2] = rgb[2]; ca = a;
        }
        for (int ch = 0; ch < 3; ++ch) { fk[i][ch] = rgb[ch].k; fc[i][ch] = rgb[ch].c; }
        fk[i][3] = a.k; fc[i][3] = a.c;
    }
}
static int fold_all(const float *shade, int stride, int n, NV *out, int textured)
{
    float km_rgb = 0, cm_rgb = 0, km_a = 0, cm_a = 0;
    fold_n(shade, stride, n);
    for (int i = 0; i < n; ++i) {
        if (!textured) { for (int ch = 0; ch < 4; ++ch) { fc[i][ch] += fk[i][ch]; fk[i][ch] = 0; } continue; }
        for (int ch = 0; ch < 3; ++ch) {
            float a = fabsf(fk[i][ch]), b = fabsf(fc[i][ch]);
            if (a > km_rgb) km_rgb = a;
            if (b > cm_rgb) cm_rgb = b;
        }
        if (fabsf(fk[i][3]) > km_a) km_a = fabsf(fk[i][3]);
        if (fabsf(fc[i][3]) > cm_a) cm_a = fabsf(fc[i][3]);
    }
    const float eps = 1.0f / 512.0f;
    if (!textured) ++nano_gl_cmb[0];
    else {
        int mr = km_rgb > eps && cm_rgb > eps, ma = km_a > eps && cm_a > eps, cg = 1, kg = 1;
#if N64_GPU_COMBINE && !defined N64_EMU_PROF
        /* device builds: the grey-test counters (cmb 4/5) are skipped, the GPU_COMBINE pass below decides */
        if (0)
#else
        if (mr)
#endif
        for (int i = 0; i < n; ++i) {
            if (fabsf(fc[i][0] - fc[i][1]) > eps || fabsf(fc[i][0] - fc[i][2]) > eps) cg = 0;
            if (fabsf(fk[i][0] - fk[i][1]) > eps || fabsf(fk[i][0] - fk[i][2]) > eps) kg = 0;
        }
        if (!mr && !ma) ++nano_gl_cmb[1];
        if (mr) { ++nano_gl_cmb[2]; nano_gl_cmb[4] += (unsigned)cg; nano_gl_cmb[5] += (unsigned)kg; }
        if (ma) ++nano_gl_cmb[3];
#if !N64_GPU_COMBINE
        if (dec_cycles == 2) ++nano_gl_cmb[7];
#endif
        int ta_rgb = 0;
        for (int i = 0; i < dec_cycles * 2; i += 2)
            for (int j = 0; j < 4; ++j) ta_rgb |= dec[i][j] == TEXEL0_ALPHA || dec[i][j] == TEXEL1_ALPHA;
#if !N64_GPU_COMBINE
        nano_gl_cmb[6] += (unsigned)ta_rgb;
#else
        (void)ta_rgb;
#endif
    }
#if N64_GPU_COMBINE
    /* mixed rgb with a grey k or c, both in range, alpha T.a or unused: exact on the GPU */
    if (textured && km_rgb > eps && cm_rgb > eps && (prog_ok[P_TG] || prog_ok[P_TK])) {
        int cg = 1, kg = 1, rng = 1, alp = 1;
        for (int i = 0; i < n; ++i) {
            for (int ch = 0; ch < 3; ++ch)
                if (fk[i][ch] < -eps || fk[i][ch] > 1.0f + eps || fc[i][ch] < -eps || fc[i][ch] > 1.0f + eps) rng = 0;
            if (fabsf(fc[i][0] - fc[i][1]) > eps || fabsf(fc[i][0] - fc[i][2]) > eps) cg = 0;
            if (fabsf(fk[i][0] - fk[i][1]) > eps || fabsf(fk[i][0] - fk[i][2]) > eps) kg = 0;
            if (tri_blend && (fabsf(fk[i][3] - 1.0f) > eps || fabsf(fc[i][3]) > eps)) alp = 0;
        }
        /* diag (replaces the texel-alpha/2-cycle counts): grey draws refused for range, for alpha */
        if (cg || kg) { nano_gl_cmb[6] += (unsigned)!rng; nano_gl_cmb[7] += (unsigned)(rng && !alp); }
        int ok = rng && alp;
        int p = !ok ? -1 : cg && prog_ok[P_TG] ? P_TG : kg && prog_ok[P_TK] ? P_TK : -1;
        if (p >= 0) {
            for (int i = 0; i < n; ++i) {
                uint8_t *c = out[i].c;
                if (p == P_TG) { for (int ch = 0; ch < 3; ++ch) c[ch] = u8c(fk[i][ch]); c[3] = u8c(fc[i][0]); }
                else { for (int ch = 0; ch < 3; ++ch) c[ch] = u8c(fc[i][ch]); c[3] = u8c(fk[i][0]); }
            }
            ++nano_gl_cmb[8];
            return p;
        }
    }
#endif
    /* rgb: 0 constant, 1 texture; mixed: the texture times (k + c) when the texture dominates */
    int trgb = textured && km_rgb > eps && km_rgb * 2.0f >= cm_rgb;
    int ta = textured && km_a > eps && km_a * 2.0f >= cm_a;
    int p = trgb ? (ta ? P_TC : P_TRGB) : (ta ? P_TA : P_C);
    if (!prog_ok[p]) {
        if (p == P_TRGB && prog_ok[P_TC]) { p = P_TC; ta = 1; for (int i = 0; i < n; ++i) { fk[i][3] = fc[i][3]; fc[i][3] = 0; } }
        else { p = P_C; trgb = ta = 0; }
    }
    for (int i = 0; i < n; ++i) {
        uint8_t *c = out[i].c;
        for (int ch = 0; ch < 3; ++ch) c[ch] = u8c(trgb ? fk[i][ch] + fc[i][ch] : fc[i][ch] + (textured ? 0.5f * fk[i][ch] : 0.0f));
        c[3] = u8c(ta ? fk[i][3] + fc[i][3] : fc[i][3] + (textured ? fk[i][3] : 0.0f));
    }
    return p;
}

/* ---------------- render state from gDP / gSP ---------------- */

static void blend_mode(void)
{
    u32 blender = gDP.otherMode.l >> 16, b1 = blender & 0xcccc, b2 = blender & 0x3333;
    int on = 1, sf = GL_SRC_ALPHA, df = GL_ONE_MINUS_SRC_ALPHA;
    switch (gDP.otherMode.cycleType) {
    case G_CYC_FILL: on = 0; break;
    case G_CYC_COPY: sf = GL_ONE; df = GL_ZERO; on = 0; break;
    case G_CYC_2CYCLE:
        if (gDP.otherMode.forceBlender && gDP.otherMode.depthCompare) break;
        switch (b1 + b2) {
        case BLEND_PASS + (BLEND_PASS >> 2): case BLEND_FOG_APRIM + (BLEND_PASS >> 2):
        case BLEND_FOG_MEM_FOG_MEM + (BLEND_OPA >> 2): case BLEND_FOG_APRIM + (BLEND_OPA >> 2):
        case BLEND_FOG_ASHADE + (BLEND_OPA >> 2): case BLEND_BI_AFOG + (BLEND_OPA >> 2):
        case BLEND_FOG_ASHADE + (BLEND_NOOP >> 2): case BLEND_NOOP + (BLEND_OPA >> 2):
        case BLEND_NOOP4 + (BLEND_NOOP >> 2): case BLEND_FOG_ASHADE + (BLEND_PASS >> 2):
        case BLEND_FOG_3 + (BLEND_PASS >> 2):
            on = 0; break;
        case BLEND_PASS + (BLEND_OPA >> 2):
            on = gDP.otherMode.cvgXAlpha && gDP.otherMode.alphaCvgSel; break;
        case BLEND_PASS + (BLEND_XLU >> 2): case BLEND_FOG_ASHADE + (BLEND_XLU >> 2):
        case BLEND_FOG_APRIM + (BLEND_XLU >> 2): case BLEND_FOG_MEM_FOG_MEM + (BLEND_PASS >> 2):
        case BLEND_XLU + (BLEND_XLU >> 2): case BLEND_BI_AFOG + (BLEND_XLU >> 2):
        case BLEND_XLU + (BLEND_FOG_MEM_IN_MEM >> 2): case BLEND_PASS + (BLEND_FOG_MEM_IN_MEM >> 2):
            break;
        case BLEND_FOG_ASHADE + 0x0301: df = GL_ZERO; break;
        case 0x0c08 + 0x1111: sf = GL_ZERO; df = GL_DST_ALPHA; break;
        default: if (b2 == (BLEND_PASS >> 2)) on = 0; break;
        }
        break;
    default:
        if (gDP.otherMode.forceBlender && gDP.otherMode.depthCompare && b1 != BLEND_FOG_ASHADE) break;
        switch (b1) {
        case BLEND_XLU: case BLEND_BI_AIN: case BLEND_FOG_MEM: case BLEND_FOG_MEM_IN_MEM:
        case BLEND_BLENDCOLOR: case 0x00c0: break;
        case BLEND_MEM_ALPHA_IN: sf = GL_ZERO; df = GL_DST_ALPHA; break;
        case BLEND_OPA: case BLEND_PASS: case BLEND_NOOP: case BLEND_FOG_ASHADE:
        case BLEND_FOG_MEM_3: case BLEND_BI_AFOG: on = 0; break;
        case BLEND_FOG_APRIM: sf = GL_ONE_MINUS_SRC_ALPHA; df = GL_ZERO; break;
        case BLEND_NOOP3: case BLEND_NOOP5: case BLEND_MEM: sf = GL_ZERO; df = GL_ONE; break;
        default: break;
        }
    }
    /* no alpha test on the MBX: cut-out modes blend instead */
    if (!on && gDP.otherMode.cycleType < G_CYC_COPY &&
        ((gDP.otherMode.alphaCompare == G_AC_THRESHOLD && !gDP.otherMode.alphaCvgSel) || gDP.otherMode.cvgXAlpha)) {
        on = 1; sf = GL_SRC_ALPHA; df = GL_ONE_MINUS_SRC_ALPHA;
    }
    tri_blend = on; tri_sf = sf; tri_df = df;
}

void OGL_UpdateCullFace()
{
    tri_cull = 0; tri_skip = 0;
    if (config.enableFaceCulling && (gSP.geometryMode & G_CULL_BOTH)) {
        if ((gSP.geometryMode & G_CULL_BACK) && (gSP.geometryMode & G_CULL_FRONT)) tri_skip = 1;
        else { tri_cull = 1; tri_cullmode = (gSP.geometryMode & G_CULL_BACK) ? GL_BACK : GL_FRONT; }
    }
}
void OGL_UpdateViewport() {}
void OGL_UpdateScissor() {}   /* the scissor would cost clip planes (a fourth leaves the GPU path) */
void OGL_UpdateScale()
{
    if (VI.width == 0 || VI.height == 0) return;
    OGL.scaleX = (float)config.framebuffer.width / (float)VI.width;
    OGL.scaleY = (float)config.framebuffer.height / (float)VI.height;
}
static void tri_viewport_calc(int *v)
{
    int x = config.framebuffer.xpos + (int)(gSP.viewport.x * OGL.scaleX);
    int y = config.framebuffer.ypos + (int)((VI.height - (gSP.viewport.y + gSP.viewport.height)) * OGL.scaleY);
    int w = (int)(gSP.viewport.width * OGL.scaleX);
    int h = (int)(gSP.viewport.height * OGL.scaleY);
    if (w <= 0 || h <= 0) { x = config.framebuffer.xpos; y = config.framebuffer.ypos; w = config.framebuffer.width; h = config.framebuffer.height; }
    v[0] = x; v[1] = y; v[2] = w; v[3] = h;
}
static void tri_viewport(void)
{
    int v[4]; tri_viewport_calc(v);
    set_viewport(v[0], v[1], v[2], v[3]);
}
/* N64_MERGE_DRAWS: a triangle draw whose GL state (program, texture unit, viewport, cull,
 * depth, blend) equals the previous triangle draw's is appended to it, and the GL draw is
 * issued only when the state changes or anything else touches GL: every texture call in
 * Textures.cpp (gl_merge_flush hook), rectangles, clears and the frame end flush first.
 * Exact: the same triangles in the same order under the same state. 0 = one GL draw each. */
#ifndef N64_MERGE_DRAWS
#define N64_MERGE_DRAWS 0
#endif
#if N64_MERGE_DRAWS
static NV mnv[256];
static GLubyte midx[ELEMBUFF_SIZE];
static int mn, mni, mkey[14];
static uint32_t merge_us;   /* time in held-back draws issued from inside st/tu: counted in dr only */
#define MERGE_US merge_us
extern "C" unsigned nano_gl_merged;
unsigned nano_gl_merged;   /* triangle draws appended to the previous one */
extern "C" void nano_gl_merge_flush(void)
{
    if (!mni) return;
    uint32_t td = n64_usec();
    glDrawElements(GL_TRIANGLES, mni, GL_UNSIGNED_BYTE, midx);
    td = n64_usec() - td; nano_gl_us_draw += td; merge_us += td;
    ++frame_draws; ++nano_gl_draws; nano_gl_tris += (unsigned)mni / 3u;
    mn = mni = 0;
}
#define MERGE_FLUSH() nano_gl_merge_flush()
#else
#define MERGE_FLUSH() ((void)0)
#define MERGE_US 0u
#endif

void OGL_UpdateStates()
{
    decode_combiner();
    if (gSP.changed & CHANGED_GEOMETRYMODE) OGL_UpdateCullFace();
    tri_dtest = (gSP.geometryMode & G_ZBUFFER) ? 1 : 0;
    if (gDP.otherMode.cycleType <= G_CYC_2CYCLE) {
        tri_dfunc = gDP.otherMode.depthCompare ? (gDP.otherMode.depthMode == ZMODE_DEC ? GL_LEQUAL : GL_LESS) : GL_ALWAYS;
        tri_dmask = gDP.otherMode.depthUpdate;
    } else { tri_dfunc = GL_ALWAYS; tri_dmask = 0; }
    if (gDP.changed & (CHANGED_RENDERMODE | CHANGED_CYCLETYPE)) blend_mode();
    if (((gSP.changed & CHANGED_TEXTURE) || (gDP.changed & (CHANGED_TILE | CHANGED_TMEM))) && tex_tile >= 0) {
        uint32_t t0 = n64_usec(), m0 = MERGE_US; TextureCache_Update(tex_tile); nano_gl_us_tu += n64_usec() - t0 - (MERGE_US - m0);
    }
    gDP.changed &= CHANGED_TILE | CHANGED_TMEM;
    gSP.changed &= CHANGED_TEXTURE | CHANGED_MATRIX;
}
static void colours_now(void)
{
    prim_c[0] = gDP.primColor.r; prim_c[1] = gDP.primColor.g; prim_c[2] = gDP.primColor.b; prim_c[3] = gDP.primColor.a;
    env_c[0] = gDP.envColor.r; env_c[1] = gDP.envColor.g; env_c[2] = gDP.envColor.b; env_c[3] = gDP.envColor.a;
    prim_lod = gDP.primColor.l;
}
static inline int textured_now(void)
{
    return tex_tile >= 0 && cache.current[tex_tile] && gSP.textureTile[tex_tile];
}

/* ---------------- drawing ---------------- */
#ifndef N64_NEAR_CLIP
#define N64_NEAR_CLIP 0
#endif
#if N64_NEAR_CLIP
/* Triangles that cross the near plane (some z < -w) appear exactly when a race starts in
 * MK64 and RR64 (camera low behind the car: road under and behind it), and from that frame
 * on every GPU scene failed on the device (TA overflow 0x20 after ~8 ms). They are clipped
 * here, on the CPU, against z + w >= 0 and w >= NEAR_W, so the TA only sees vertices in front
 * of the camera. Clip-space interpolation of every attribute is exact (the GPU then
 * interpolates perspective-correctly). Few per frame (2..76), so the cost is small. */
#define NEAR_W 1e-5f
struct CV { float p[6]; float s[4]; };   /* x y z w u v, shade r g b a */
static int clip_poly(const CV *in, int n, CV *out, int plane)
{
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const CV &a = in[i], &b = in[(i + 1) % n];
        float da = plane ? a.p[3] - NEAR_W : a.p[2] + a.p[3], db = plane ? b.p[3] - NEAR_W : b.p[2] + b.p[3];
        if (da >= 0.0f) out[m++] = a;
        if ((da >= 0.0f) != (db >= 0.0f)) {
            float t = da / (da - db);
            CV &o = out[m++];
            for (int k = 0; k < 6; ++k) o.p[k] = a.p[k] + (b.p[k] - a.p[k]) * t;
            for (int k = 0; k < 4; ++k) o.s[k] = a.s[k] + (b.s[k] - a.s[k]) * t;
        }
    }
    return m;
}
#endif
void OGL_AddTriangle(int v0, int v1, int v2)
{
    OGL.triangles.elements[OGL.triangles.num++] = v0;
    OGL.triangles.elements[OGL.triangles.num++] = v1;
    OGL.triangles.elements[OGL.triangles.num++] = v2;
}

void OGL_DrawTriangles()
{
    if (OGL.renderingToTexture && config.ignoreOffscreenRendering) { OGL.triangles.num = 0; return; }
    if (OGL.triangles.num == 0) return;
    if (!gl_ready) { OGL.triangles.num = 0; __indexmap_clear(); return; }
    uint32_t t0 = n64_usec();
    if (gSP.changed || gDP.changed) { uint32_t ts = n64_usec(), m0 = MERGE_US; OGL_UpdateStates(); nano_gl_us_state += n64_usec() - ts - (MERGE_US - m0); }
    if (tri_skip) goto done;
    {
        uint32_t tv = n64_usec();
        colours_now();
        int textured = textured_now();
        CachedTexture *ct = textured ? cache.current[tex_tile] : 0;
        gDPTile *tt = textured ? gSP.textureTile[tex_tile] : 0;
        float ss = 0, st = 0, os = 0, ot = 0, cs = 0, ctt = 0;
        if (textured) {
            ss = gSP.texture.scales * ct->shiftScaleS; st = gSP.texture.scalet * ct->shiftScaleT;
            os = ct->offsetS - tt->fuls; ot = ct->offsetT - tt->fult;
            cs = ct->scaleS; ctt = ct->scaleT;
        }
        if (++stamp_gen == 0) { memset(stamp, 0, sizeof stamp); stamp_gen = 1; }
        int n = 0, ni = 0;
        static float shade[VERTBUFF_SIZE + 4][4];
#if N64_NEAR_CLIP
        static uint8_t near_idx[64][3]; int nnear = 0;
#endif
        for (int i = 0; i + 2 < OGL.triangles.num; i += 3) {
            const GLubyte *e = &OGL.triangles.elements[i];
            const SPVertex *a = &OGL.triangles.vertices[e[0]], *b = &OGL.triangles.vertices[e[1]], *c = &OGL.triangles.vertices[e[2]];
            if (a->clip & b->clip & c->clip) continue;       /* wholly outside one frustum side */
#if N64_NEAR_CLIP
            int near_tri = (a->z < -a->w) | (b->z < -b->w) | (c->z < -c->w) | (a->w < NEAR_W) | (b->w < NEAR_W) | (c->w < NEAR_W);
            if (near_tri && (a->z < -a->w) & (b->z < -b->w) & (c->z < -c->w)) continue;   /* wholly behind the near plane */
#endif
            {
                int nz = (a->z < -a->w) | (b->z < -b->w) | (c->z < -c->w), nw = (a->w <= 0.0f) | (b->w <= 0.0f) | (c->w <= 0.0f);
                nano_gl_geo[6] += (unsigned)nz; nano_gl_geo[7] += (unsigned)nw; nano_gl_geo[3] += (unsigned)nz; ++geo_tris;
                if (!(a->w == a->w && b->w == b->w && c->w == c->w && a->x - a->x == 0.0f && b->x - b->x == 0.0f && c->x - c->x == 0.0f)) ++nano_gl_geo[4];
            }
            for (int j = 0; j < 3; ++j) {
                unsigned v = e[j];
                if (stamp[v] != stamp_gen) {
                    stamp[v] = stamp_gen; remap[v] = (uint8_t)n;
                    const SPVertex *s = &OGL.triangles.vertices[v];
                    NV *o = &nv[n];
                    o->x = s->x; o->y = s->y; o->z = s->z; o->w = s->w;
                    if (textured) { o->u = (s->s * ss + os) * cs; o->v = (s->t * st + ot) * ctt; }
                    else o->u = o->v = 0;
                    shade[n][0] = s->r; shade[n][1] = s->g; shade[n][2] = s->b; shade[n][3] = s->a;
                    ++n;
                }
#if N64_NEAR_CLIP
                if (near_tri) { if (nnear < 64) near_idx[nnear][j] = remap[v]; continue; }
#endif
                nidx[ni++] = remap[v];
            }
#if N64_NEAR_CLIP
            if (near_tri && nnear < 64) ++nnear;
#endif
        }
#if N64_NEAR_CLIP
        /* the near-crossing triangles, clipped: a fan of up to 5 new vertices each */
        for (int t = 0; t < nnear && n + 5 <= 255 && ni + 9 <= ELEMBUFF_SIZE; ++t) {
            CV poly[3], p1[8], p2[8];
            for (int j = 0; j < 3; ++j) {
                const NV &o = nv[near_idx[t][j]]; const float *sh = shade[near_idx[t][j]];
                poly[j].p[0] = o.x; poly[j].p[1] = o.y; poly[j].p[2] = o.z; poly[j].p[3] = o.w; poly[j].p[4] = o.u; poly[j].p[5] = o.v;
                for (int k = 0; k < 4; ++k) poly[j].s[k] = sh[k];
            }
            int m = clip_poly(poly, 3, p1, 0);
            if (m >= 3) m = clip_poly(p1, m, p2, 1);
            if (m < 3) continue;
            if (m > 5) m = 5;
            int base = n;
            for (int j = 0; j < m; ++j, ++n) {
                NV *o = &nv[n];
                o->x = p2[j].p[0]; o->y = p2[j].p[1]; o->z = p2[j].p[2]; o->w = p2[j].p[3]; o->u = p2[j].p[4]; o->v = p2[j].p[5];
                for (int k = 0; k < 4; ++k) shade[n][k] = p2[j].s[k];
            }
            for (int j = 1; j + 1 < m; ++j) { nidx[ni++] = (GLubyte)base; nidx[ni++] = (GLubyte)(base + j); nidx[ni++] = (GLubyte)(base + j + 1); }
            ++nano_gl_geo[8];
        }
#endif
        {   uint32_t tf = n64_usec(); nano_gl_us_vtx += tf - tv; tv = tf; }
        if (ni) {
            if (textured) ++nano_gl_probe[5];
            int p = fold_all(&shade[0][0], 4, n, nv, textured);
#if N64_MERGE_DRAWS
            int key[14] = { p, tex_tile, 0, 0, 0, 0, tri_cull, tri_cullmode, tri_dtest, tri_dfunc, tri_dmask, tri_blend, tri_sf, tri_df };
            tri_viewport_calc(&key[2]);
            if (mni && mn + n <= 256 && mni + ni <= ELEMBUFF_SIZE && !memcmp(key, mkey, sizeof key)) {
                memcpy(&mnv[mn], nv, (size_t)n * sizeof(NV));
                for (int k = 0; k < ni; ++k) midx[mni + k] = (GLubyte)(nidx[k] + mn);
                mn += n; mni += ni; ++nano_gl_merged;
                nano_gl_us_fold += n64_usec() - tv;
                goto done;
            }
            { uint32_t m0 = merge_us; nano_gl_merge_flush(); tv += merge_us - m0; }   /* fd excludes the flushed draw */
            memcpy(mkey, key, sizeof key);
            memcpy(mnv, nv, (size_t)n * sizeof(NV)); memcpy(midx, nidx, (size_t)ni);
            mn = n; mni = ni;
            use_prog(p, tex_tile);
            set_arrays(mnv);
            set_viewport(key[2], key[3], key[4], key[5]);
#else
            use_prog(p, tex_tile);
            set_arrays(nv); ARR_FORGET();
            tri_viewport();
#endif
            set_cull(tri_cull, tri_cullmode);
            set_depth(tri_dtest, tri_dfunc, tri_dmask);
            set_blend(tri_blend, tri_sf, tri_df);
            {   /* diag: draws whose GL state equals the previous draw's (could be merged) */
                unsigned key[10] = { (unsigned)p, (unsigned)tex_tile, textured ? ct->glName : 0u, (unsigned)gs.vp[0], (unsigned)gs.vp[2] << 16 | (unsigned)gs.vp[3],
                                     (unsigned)gs.cull, (unsigned)gs.dtest << 8 | (unsigned)gs.dmask, (unsigned)gs.dfunc, (unsigned)gs.blend, (unsigned)gs.sf << 16 | (unsigned)gs.df };
                if (last_kind == 1 && !memcmp(key, last_key, sizeof key)) ++nano_gl_geo[9];
                memcpy(last_key, key, sizeof key); last_kind = 1;
            }
            uint32_t td = n64_usec();
            nano_gl_us_fold += td - tv;
#if !N64_MERGE_DRAWS
            glDrawElements(GL_TRIANGLES, ni, GL_UNSIGNED_BYTE, nidx);
            nano_gl_us_draw += n64_usec() - td;
            ++frame_draws; ++nano_gl_draws; nano_gl_tris += (unsigned)ni / 3u;
#else
            (void)td;
#endif
        }
    }
done:
    OGL.triangles.num = 0;
    __indexmap_clear();
    n64_us_rdp += n64_usec() - t0;
}

void OGL_DrawLine(int v0, int v1, float width)
{
    (void)v0; (void)v1; (void)width;   /* lines are rare (debug, some F3DEX2 games): skipped */
}

static void rect_xy(NV *r, float ulx, float uly, float lrx, float lry, float z)
{
    float x0 = ulx * (2.0f * VI.rwidth) - 1.0f, y0 = uly * (-2.0f * VI.rheight) + 1.0f;
    float x1 = lrx * (2.0f * VI.rwidth) - 1.0f, y1 = lry * (-2.0f * VI.rheight) + 1.0f;
    r[0].x = x0; r[0].y = y0; r[1].x = x1; r[1].y = y0; r[2].x = x0; r[2].y = y1; r[3].x = x1; r[3].y = y1;
    for (int i = 0; i < 4; ++i) { r[i].z = z; r[i].w = 1.0f; }
}
static void rect_state(int depth_test)
{
    set_viewport(config.framebuffer.xpos, config.framebuffer.ypos, config.framebuffer.width, config.framebuffer.height);
    set_cull(0, 0);
    set_depth(depth_test, tri_dfunc, tri_dmask);
    set_blend(tri_blend, tri_sf, tri_df);
}
static NV rv[4];

void OGL_DrawRect(int ulx, int uly, int lrx, int lry, float *color)
{
    MERGE_FLUSH();
    if (OGL.renderingToTexture && config.ignoreOffscreenRendering) return;
    if (!gl_ready) return;
    uint32_t t0 = n64_usec();
    if (gSP.changed || gDP.changed) OGL_UpdateStates();
    colours_now();
    rect_xy(rv, (float)ulx, (float)uly, (float)(lrx + 1), (float)(lry + 1), gSP.viewport.nearz);
    float shade[4] = { color[0], color[1], color[2], color[3] };
    if (gDP.otherMode.cycleType == G_CYC_FILL) {
        uint8_t c[4] = { u8c(color[0]), u8c(color[1]), u8c(color[2]), 255 };
        for (int i = 0; i < 4; ++i) memcpy(rv[i].c, c, 4);
        use_prog(P_C, 0);
    } else {
        float k[4], cc[4];
        fold(shade, k, cc);
        uint8_t c[4] = { u8c(k[0] + cc[0]), u8c(k[1] + cc[1]), u8c(k[2] + cc[2]), u8c(k[3] + cc[3]) };
        for (int i = 0; i < 4; ++i) memcpy(rv[i].c, c, 4);
        use_prog(P_C, 0);
    }
    for (int i = 0; i < 4; ++i) rv[i].u = rv[i].v = 0;
    set_arrays(rv); ARR_FORGET();
    rect_state(tri_dtest && gDP.otherMode.cycleType <= G_CYC_2CYCLE);
    last_kind = 0; glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ++frame_draws; ++nano_gl_draws;
    n64_us_rdp += n64_usec() - t0;
}

void OGL_DrawTexturedRect(float ulx, float uly, float lrx, float lry, float uls, float ult, float lrs, float lrt, bool flip)
{
    MERGE_FLUSH();
    if (OGL.renderingToTexture && config.ignoreOffscreenRendering) return;
    if (!gl_ready) return;
    uint32_t t0 = n64_usec();
    if (gSP.changed || gDP.changed) OGL_UpdateStates();
    colours_now();
    float z = (gDP.otherMode.depthSource == G_ZS_PRIM) ? gDP.primDepth.z : gSP.viewport.nearz;
    rect_xy(rv, ulx, uly, lrx, lry, z);
    int textured = textured_now();
    if (textured) ++nano_gl_probe[5];
    float s0 = 0, t0f = 0, s3 = 0, t3 = 0;
    if (textured) {
        int u = tex_tile;
        CachedTexture *ct = cache.current[u];
        gDPTile *tt = gSP.textureTile[u];
        s0 = uls * ct->shiftScaleS - tt->fuls; t0f = ult * ct->shiftScaleT - tt->fult;
        s3 = (lrs + 1.0f) * ct->shiftScaleS - tt->fuls; t3 = (lrt + 1.0f) * ct->shiftScaleT - tt->fult;
        if (ct->maskS && !ct->mirrorS && fmodf(s0, (float)ct->width) == 0.0f) { s3 -= s0; s0 = 0.0f; }
        if (ct->maskT && !ct->mirrorT && fmodf(t0f, (float)ct->height) == 0.0f) { t3 -= t0f; t0f = 0.0f; }
        glActiveTexture(GL_TEXTURE0 + u);
        /* through the texture cache, which remembers each texture's parameters */
        if (s0 >= 0.0f && s3 <= (float)ct->width) TextureCache_Param(u, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        if (t0f >= 0.0f && t3 <= (float)ct->height) TextureCache_Param(u, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (gDP.otherMode.cycleType == G_CYC_COPY && !config.texture.forceBilinear) {
            TextureCache_Param(u, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            TextureCache_Param(u, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        s0 *= ct->scaleS; s3 *= ct->scaleS; t0f *= ct->scaleT; t3 *= ct->scaleT;
    }
    rv[0].u = s0; rv[0].v = t0f; rv[3].u = s3; rv[3].v = t3;
    if (flip) { rv[1].u = s0; rv[1].v = t3; rv[2].u = s3; rv[2].v = t0f; }
    else { rv[1].u = s3; rv[1].v = t0f; rv[2].u = s0; rv[2].v = t3; }
    static const float black[4 * 4] = { 0 };
    int p = fold_all(black, 4, 4, rv, textured);
    use_prog(p, tex_tile);
    set_arrays(rv); ARR_FORGET();
    rect_state(tri_dtest && gDP.otherMode.cycleType <= G_CYC_2CYCLE);
    last_kind = 0; glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ++frame_draws; ++nano_gl_draws;
    n64_us_rdp += n64_usec() - t0;
}

/* glClear works only before the first draw of a GL frame; later clears are drawn */
void OGL_ClearDepthBuffer()
{
    MERGE_FLUSH();
    if (OGL.renderingToTexture && config.ignoreOffscreenRendering) return;
    if (!gl_ready) return;
    if (!frame_draws) {
        set_depth(gs.dtest == 1, gs.dfunc, 1);
        glClearDepthf(1.0f);
        last_kind = 0; glClear(GL_DEPTH_BUFFER_BIT);
        return;
    }
    /* far-plane quad that writes depth and keeps the colour */
    rect_xy(rv, 0, 0, (float)VI.width, (float)VI.height, 1.0f);
    for (int i = 0; i < 4; ++i) { memset(rv[i].c, 0, 4); rv[i].u = rv[i].v = 0; }
    use_prog(P_C, 0);
    set_arrays(rv); ARR_FORGET();
    set_viewport(config.framebuffer.xpos, config.framebuffer.ypos, config.framebuffer.width, config.framebuffer.height);
    set_cull(0, 0);
    set_depth(1, GL_ALWAYS, 1);
    set_blend(1, GL_ZERO, GL_ONE);
    last_kind = 0; glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ++frame_draws;
}

void OGL_ClearColorBuffer(float *color)
{
    MERGE_FLUSH();
    if (OGL.renderingToTexture && config.ignoreOffscreenRendering) return;
    if (!gl_ready) return;
    if (!frame_draws) {
        glClearColor(color[0], color[1], color[2], 1.0f);
        last_kind = 0; glClear(GL_COLOR_BUFFER_BIT);
        return;
    }
    rect_xy(rv, 0, 0, (float)VI.width, (float)VI.height, 0.0f);
    uint8_t c[4] = { u8c(color[0]), u8c(color[1]), u8c(color[2]), 255 };
    for (int i = 0; i < 4; ++i) { memcpy(rv[i].c, c, 4); rv[i].u = rv[i].v = 0; }
    use_prog(P_C, 0);
    set_arrays(rv); ARR_FORGET();
    set_viewport(config.framebuffer.xpos, config.framebuffer.ypos, config.framebuffer.width, config.framebuffer.height);
    set_cull(0, 0);
    set_depth(0, GL_ALWAYS, 0);
    set_blend(0, 0, 0);
    last_kind = 0; glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    ++frame_draws;
}

/* ---------------- frames ---------------- */
static inline uint16_t to565(uint32_t v) { return (uint16_t)(((v >> 8) & 0xf800) | ((v >> 5) & 0x7e0) | ((v >> 3) & 0x1f)); }
static uint8_t row_rgba[320 * 4];
#ifndef N64_ALIAS_READBACK
#define N64_ALIAS_READBACK 0   /* off by default since the 362b9e8c device failure (see the Makefile) */
#endif
#ifndef N64_MK64_FIX
#define N64_MK64_FIX 0
#endif
#ifndef N64_PIC_COLS
#define N64_PIC_COLS 0
#endif
#ifndef N64_COPY_PLD
#define N64_COPY_PLD 1   /* frame copy-out: preload the cached alias ahead of the reads */
#endif
#ifndef N64_DIRECT_OUT
#define N64_DIRECT_OUT 0   /* see port.h: the GPU copy also writes the LCD back buffer */
#endif
#ifndef N64_DEFER_COLLECT
#define N64_DEFER_COLLECT 0   /* swap starts the GPU render and returns; the copy waits for the next VI or display list */
#endif
#if N64_DEFER_COLLECT && !GL2_EGL_END_ASYNC
#error "N64_DEFER_COLLECT needs GL2_EGL_END_ASYNC (Makefile GL2DEFS)"
#endif
static void swap_tail(void);
#if N64_DEFER_COLLECT
static uint8_t defer_pending;
#endif
#define OUT_X 56u          /* the app's landscape picture column (n64_main.c OX) */
#if N64_DIRECT_OUT && N64_COPY_PLD && defined(__arm__)
/* 4 words per STM: the LCD back buffer is Strongly-ordered (one bus write per store otherwise) */
static inline void out4(uint32_t *&o, const uint32_t *t)
{
    __asm__ volatile("ldmia %1, {r0-r3}\n\tstmia %0!, {r0-r3}" : "+r"(o) : "r"(t) : "r0", "r1", "r2", "r3", "memory");
}
#else
#undef N64_DIRECT_OUT
#define N64_DIRECT_OUT 0
#endif
static GLuint sweep_tex;   /* see OGL_SwapBuffers */
static unsigned alias_rec0;   /* recoveries when the alias readback started */
/* invalidate D-cache lines of a cached alias range (32-byte lines; read-only use, so no dirty data is lost) */
static void dcache_drop(const void *p, uintptr_t bytes)
{
    for (uintptr_t l = (uintptr_t)p & ~(uintptr_t)31; l < (uintptr_t)p + bytes; l += 32u) __asm__ volatile("mcr p15, 0, %0, c7, c6, 1" : : "r"(l) : "memory");
    __asm__ volatile("dsb" : : : "memory");
}

/* End the GL frame (synchronously) and copy it into the app's picture */
void OGL_SwapBuffers()
{
    MERGE_FLUSH();
    if (!gl_ready || !frame_draws) return;
    if (nano_gl_geo[6] > nano_gl_geo[0]) nano_gl_geo[0] = nano_gl_geo[6];
    if (nano_gl_geo[7] > nano_gl_geo[1]) nano_gl_geo[1] = nano_gl_geo[7];
    if (geo_tris > nano_gl_geo[2]) nano_gl_geo[2] = geo_tris;
    if (frame_draws > nano_gl_geo[5]) nano_gl_geo[5] = frame_draws;
    nano_gl_geo[6] = nano_gl_geo[7] = geo_tris = 0; last_kind = 0;
    ++nano_gl_swaps;
#if N64_DEFER_COLLECT
    /* Queued window surface: start the render and let the game run while the GPU draws; the
     * picture is read at the next VI or display list (nano_gl_collect), with the GPU idle and
     * no frame open, as here. 1 = not possible (frame still open): end it below as before. */
    {   uint32_t t0 = n64_usec();
        int k = gl2_egl_end_async();
        nano_gl_us_wait += n64_usec() - t0;
        if (k == 0) { defer_pending = 1; ++nano_gl_fs[3]; return; }
    }
#endif
    swap_tail();
}
/* the frame end: read-back, copy-out, texture sweep */
static void swap_tail(void)
{
    /* Two read-back pixels end the frame and identify the target: qbuf(0) (queued EGL) or
     * the app's lcd_back (not queued). A match on both lets the copy read the target directly
     * (one pass) instead of 240 row reads through the rotation in glReadPixels. */
    uint8_t p0[4] = { 0 }, p1[4] = { 0 };
    unsigned sx = 40u + (nano_gl_frames * 37u) % 240u, sy = 30u + (nano_gl_frames * 53u) % 180u;
    uint32_t tw = n64_usec();
    (void)glGetError();
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p0);
    { unsigned w = n64_usec() - tw; nano_gl_us_wait += w; if (w > nano_gl_wait_max) nano_gl_wait_max = w; } tw = n64_usec();
    GLenum rerr = glGetError();
    int read_bad = rerr != GL_NO_ERROR;
    if (read_bad) { if (!nano_gl_bad[0]++) nano_gl_bad[1] = nano_gl_frames; nano_gl_bad[2] = ((unsigned)VI.width << 16) | (VI.height & 0xffffu); nano_gl_bad[6] = ((unsigned)gs.vp[2] << 16) | (gs.vp[3] & 0xffffu); }
    nano_gl_bad[3] = gl2_egl_recoveries(); nano_gl_bad[4] = (unsigned)gl2_egl_last_rc; nano_gl_bad[5] = (unsigned)gl2_egl_last_site;
#if N64_CLIENT_ASYNC
    {   /* the queued (asynchronous) triangle draws are turned off for the session after 2 GPU
         * recoveries while they are on: synchronous submission is the proven path */
        static uint32_t r0, r0_ok;
        if (!r0_ok) { r0 = gl2_egl_recoveries(); r0_ok = 1; }
        if (gl2_client_async_on && gl2_egl_recoveries() - r0 >= 2u) gl2_client_async_on = 0;
    }
#endif
#ifdef N64_GL_FAILTEST
    if (nano_gl_frames >= N64_GL_FAILTEST) nano_gl_failed = 3;
#endif
    /* Give up on the GPU only for lasting trouble: 8 recoveries within 600 GL frames (an
     * occasional slow frame that times out is recovered and does not count up for ever), or
     * readbacks failing for 20 frames and 2 s in a row. */
    if ((nano_gl_frames - rec_frame) >= 600u) { rec_frame = nano_gl_frames; rec_base = gl2_egl_recoveries(); }
    if (!N64_NEVER_SOFT && gl2_egl_recoveries() - rec_base >= 8u) nano_gl_failed = 2;
    if (read_bad) {   /* no picture this frame: keep the last one */
        if (!bad_frames) bad_since = n64_usec();
        if (++bad_frames > nano_gl_bad[7]) nano_gl_bad[7] = bad_frames;
        /* the failed scene's kernel timings (us): [0] TA wait, [1] ISP wait, [2] render total, [3] count */
        if (n64_mbx_timings && bad_frames == 1u) { uint32_t tm[12]; n64_mbx_timings(tm); nano_gl_failtm[0] = tm[2]; nano_gl_failtm[1] = tm[5]; nano_gl_failtm[2] = tm[8]; ++nano_gl_failtm[3]; }
        /* N64_NEVER_SOFT: soft RDP is unplayable, so only give up when the GPU never showed a picture */
        if (bad_frames >= 20u && n64_usec() - bad_since >= (N64_NEVER_SOFT ? 5000000u : 2000000u) && (!N64_NEVER_SOFT || !good_frames)) nano_gl_failed = 1;
        frame_draws = 0; ++nano_gl_frames;
        return;
    }
    bad_frames = 0; ++good_frames;
    glReadPixels((GLint)sx, (GLint)sy, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p1);
    direct_target = 0;
    for (int k = 0; k < 2 && !direct_target; ++k) {
        int i = k ? 1 - tgt_kind : tgt_kind;
        uint32_t *t = i ? (lcd_back_fn ? lcd_back_fn() : 0) : qbuf0();
        if (t && px_match(t[0 * 240 + 0], p0) && px_match(t[sx * 240 + sy], p1)) { direct_target = t; tgt_kind = i; }
    }
    if (direct_target) {
        /* landscape target: logical (x, y), bottom-left origin, is target[x * 240 + y].
         * The GPU arena is uncached (strongly ordered) for the CPU: one bus read per pixel
         * took 19.6 ms on the device. Read it through the cached alias instead (lines
         * invalidated before, and dropped after, so nothing stale stays). */
        const uint32_t *src = direct_target;
        const uintptr_t t = (uintptr_t)direct_target, bytes = 320u * 240u * 4u;
        /* The alias is checked every frame: 8 words spread over the frame must equal the
         * uncached ones, else the frame is copied again uncached. 3 mismatches, or 2 GPU
         * recoveries while it is on, turn it off for the session (counted in nano_gl_alias). */
        if (nano_gl_alias[0] == 0u) { nano_gl_alias[0] = !N64_ALIAS_READBACK ? 5u : n64_gpu_alias ? 1u : 3u; alias_rec0 = gl2_egl_recoveries(); }
        if (nano_gl_alias[0] == 1u && gl2_egl_recoveries() - alias_rec0 >= 2u) nano_gl_alias[0] = 4u;
        int alias = nano_gl_alias[0] == 1u && t >= 0x08a00000u && t + bytes <= 0x0a000000u;
        /* N64_PIC_COLS, landscape: keep the target's own order (column x, row 239 - y), so
         * the copy is one straight run, two pixels per store, and so is the app's blit */
        const int cm = N64_PIC_COLS && n64_picture_cm_ok;
        n64_picture_cm = (uint8_t)cm;
#if N64_DIRECT_OUT
        uint32_t *ofb = 0;
#endif
        for (int pass = 0; pass < 2; ++pass) {
            src = direct_target;
            if (cm) {
                if (alias) { src = (const uint32_t *)(t + n64_gpu_alias); dcache_drop(src, bytes); }
                uint32_t *d = (uint32_t *)n64_picture;
#if N64_DIRECT_OUT
                n64_out_done = 0;
                ofb = alias && pass == 0 && n64_out_fb ? n64_out_fb() : 0;
                if (ofb) {   /* the same pass also stores the panel's columns OUT_X.. (alpha opaque) */
                    uint32_t *o = ofb + OUT_X * 240u, w[8];
                    for (unsigned i = 0; i < 320u * 240u / 2u; i += 4u, src += 8) {
                        if (i + 32u < 320u * 240u / 2u) __builtin_prefetch(src + 64);
                        for (unsigned k = 0; k < 8u; ++k) w[k] = src[k] | 0xff000000u;
                        d[i] = to565(w[0]) | (uint32_t)to565(w[1]) << 16; d[i + 1] = to565(w[2]) | (uint32_t)to565(w[3]) << 16;
                        d[i + 2] = to565(w[4]) | (uint32_t)to565(w[5]) << 16; d[i + 3] = to565(w[6]) | (uint32_t)to565(w[7]) << 16;
                        out4(o, w); out4(o, w + 4);
                    }
                } else
#endif
#if N64_COPY_PLD
                if (alias)   /* cached alias: preload 8 lines (256 bytes) ahead, one per 32-byte line */
                    for (unsigned i = 0; i < 320u * 240u / 2u; i += 4u, src += 8) {
                        if (i + 32u < 320u * 240u / 2u) __builtin_prefetch(src + 64);   /* never past the frame: the drop after covers only it */
                        d[i] = to565(src[0]) | (uint32_t)to565(src[1]) << 16; d[i + 1] = to565(src[2]) | (uint32_t)to565(src[3]) << 16;
                        d[i + 2] = to565(src[4]) | (uint32_t)to565(src[5]) << 16; d[i + 3] = to565(src[6]) | (uint32_t)to565(src[7]) << 16;
                    }
                else
#endif
                for (unsigned i = 0; i < 320u * 240u / 2u; ++i, src += 2) d[i] = to565(src[0]) | (uint32_t)to565(src[1]) << 16;
                if (!alias) break;
                src = (const uint32_t *)(t + n64_gpu_alias);
            } else
            if (!alias) {   /* uncached, as in 2647e4f0 */
                for (unsigned x = 0; x < 320; ++x) {
                    const uint32_t *s = direct_target + x * 240;
                    uint16_t *d = n64_picture + 239 * 320 + x;
                    for (unsigned y = 0; y < 240; ++y, d -= 320) *d = to565(s[y]);
                }
                break;
            }
            else {
            src = (const uint32_t *)(t + n64_gpu_alias); dcache_drop(src, bytes);
            /* 16 columns at a time: 16 sequential source streams, one destination line per row */
            for (unsigned x0 = 0; x0 < 320; x0 += 16) {
                const uint32_t *s = src + x0 * 240;
                uint16_t *d = n64_picture + 239 * 320 + x0;
                for (unsigned y = 0; y < 240; ++y, d -= 320)
                    for (unsigned k = 0; k < 16; ++k) d[k] = to565(s[k * 240 + y]);
            }
            }
            int miss = 0;
            for (unsigned i = 0; i < 8u; ++i) {
                unsigned w = (i * 9601u + nano_gl_frames * 131u) % (320u * 240u);
                miss |= src[w] != ((const volatile uint32_t *)direct_target)[w];
            }
            dcache_drop(src, bytes);
#if N64_DIRECT_OUT
            if (!miss && ofb) { n64_out_done = ofb; ++nano_gl_fs[2]; }
#endif
            if (!miss) break;
            if (++nano_gl_alias[1] >= 3u) nano_gl_alias[0] = 2u;
            alias = 0;   /* copy this frame again, uncached */
        }
    } else {
        ++nano_gl_soft; n64_picture_cm = 0;
        for (unsigned y = 0; y < 240; ++y) {
            glReadPixels(0, (GLint)y, 320, 1, GL_RGBA, GL_UNSIGNED_BYTE, row_rgba);
            uint16_t *d = n64_picture + (239 - y) * 320;
            for (unsigned x = 0; x < 320; ++x) {
                const uint8_t *p = row_rgba + x * 4;
                d[x] = (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
            }
        }
    }
    /* The frame has ended and the GPU is idle: let the runtime see that. Texture storage
     * freed while a frame could still sample it ("retired") and the per-texture GPU marks are
     * dropped only when a texture is defined while the GPU is idle, and gles2n64 uploads
     * mid-frame, so they piled up until every upload failed (Mario Kart 64: white menus, bare
     * races). A tiny upload here does it; then unit 0 gets its texture back. */
    if (sweep_tex) {
        static const uint8_t px[8 * 8 * 4] = { 0 };
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sweep_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        TextureCache_Forget(0);
        if (cache.current[0]) TextureCache_Bind(0, cache.current[0]);
        else glBindTexture(GL_TEXTURE_2D, 0);
        (void)glGetError();
    }
    frame_draws = 0;
    nano_gl_us_copy += n64_usec() - tw;
    nano_gl_tex_loads = cache.misses;
    ++n64_pictures; ++nano_gl_frames;
}

void OGL_UpdateFrameTime() {}
void OGL_ReadScreen(void *dest, int *width, int *height) { (void)dest; *width = 0; *height = 0; }
int OGL_CheckError() { return 0; }
int OGL_IsExtSupported(const char *e) { (void)e; return 0; }
void OGL_ResizeWindow(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void OGL_Stop() {}

/* ---------------- start-up ---------------- */
static const char vs_src[] =
    "attribute vec4 aPosition;\n"
    "attribute vec4 aColor;\n"
    "attribute vec2 aTexCoord;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    gl_Position = aPosition;\n"
    "    vColor = aColor;\n"
    "    vTexCoord = aTexCoord;\n"
    "}\n";
static const char fs_c[] =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "void main(void) {\n"
    "    gl_FragColor = vColor;\n"
    "}\n";
static const char fs_tc[] =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    gl_FragColor = texture2D(uTex, vTexCoord) * vColor;\n"
    "}\n";
static const char fs_trgb[] =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    vec4 t = texture2D(uTex, vTexCoord);\n"
    "    gl_FragColor = vec4(t.rgb * vColor.rgb, vColor.a);\n"
    "}\n";
static const char fs_ta[] =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    vec4 t = texture2D(uTex, vTexCoord);\n"
    "    gl_FragColor = vec4(vColor.rgb, t.a * vColor.a);\n"
    "}\n";

static int shader_native;
#if N64_GPU_COMBINE
static const char fs_tg[] =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    vec4 t = texture2D(uTex, vTexCoord);\n"
    "    gl_FragColor = vec4(t.rgb * vColor.rgb + vColor.aaa, t.a);\n"
    "}\n";
static const char fs_tk[] =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vTexCoord;\n"
    "void main(void) {\n"
    "    vec4 t = texture2D(uTex, vTexCoord);\n"
    "    gl_FragColor = vec4(t.rgb * vColor.aaa + vColor.rgb, t.a);\n"
    "}\n";
#endif
static GLuint shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { glDeleteShader(s); return 0; }
#if N64_GPU_COMBINE
    {   /* diag: which programs compiled to a native combiner plan (bit per program) */
        char log[80]; log[0] = 0; glGetShaderInfoLog(s, sizeof log, NULL, log);
        shader_native = log[0] && !strncmp(log, "compiled:native", 15);
    }
#endif
    return s;
}
static int make_prog(int idx, GLuint vs, const char *fs_src)
{
    GLuint fs = shader(GL_FRAGMENT_SHADER, fs_src);
    if (!fs) return 0;
    GLuint p = glCreateProgram();
    if (!p) return 0;
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPosition");
    glBindAttribLocation(p, 1, "aColor");
    glBindAttribLocation(p, 2, "aTexCoord");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    glUseProgram(p);
    GLint loc = glGetUniformLocation(p, "uTex");
    if (loc >= 0) glUniform1i(loc, 0);
    prog_sampler[idx] = loc; prog_unit[idx] = 0;
    prog[idx] = p; prog_ok[idx] = 1;
#if N64_GPU_COMBINE
    if (shader_native) nano_gl_cmb_native |= 1u << idx;
#endif
    return 1;
}

static int egl_up(void)
{
    gl2_egl_set_orientation(1);
    dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!dpy || !eglInitialize(dpy, 0, 0)) return -1;
    const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16, EGL_NONE };
    EGLConfig cfg; EGLint ncfg = 0;
    if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) return -2;
    sfc = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)0, 0);
    if (sfc == EGL_NO_SURFACE) return -3;
    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT) return -4;
    if (!eglMakeCurrent(dpy, sfc, sfc, ctx)) return -5;
    return 0;
}

/* Where the window frame lands: the queued buffer after the texture arena,
 * else the LCD back buffer. Found by clearing to a marker and reading it. */
#ifndef GL2_TEXTURE_ARENA_BYTES
#define GL2_TEXTURE_ARENA_BYTES (GL2_MAX_TEXTURES * GL2_TEXTURE_SLOT_BYTES)
#endif
static uint32_t *qbuf0(void)
{
    return (uint32_t *)(((uintptr_t)0x08a00000u + (uintptr_t)GL2_TEXTURE_ARENA_BYTES + 0x7ffffu) & ~(uintptr_t)0x7ffffu);
}
static void find_target(void)
{
    glClearColor(0x12 / 255.0f, 0x34 / 255.0f, 0x56 / 255.0f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    uint8_t px[4] = { 0, 0, 0, 0 };
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    direct_target = 0;
    nano_gl_diag[0] = (uint32_t)px[0] << 24 | (uint32_t)px[1] << 16 | (uint32_t)px[2] << 8 | px[3];
    if (px[0] != 0x12 || px[1] != 0x34 || px[2] != 0x56) return;   /* reading fails: no frame */
    uint32_t *cand[2] = { qbuf0(), lcd_back_fn ? lcd_back_fn() : 0 };
    nano_gl_diag[1] = cand[0][0]; nano_gl_diag[2] = cand[1] ? cand[1][0] : 0;
    for (int i = 0; i < 2; ++i) {
        uint32_t *t = cand[i];
        if (!t) continue;
        if ((t[0] & 0xffffffu) == 0x123456u && (t[239 * 240 + 239] & 0xffffffu) == 0x123456u &&
            (t[100 * 240 + 17] & 0xffffffu) == 0x123456u) { direct_target = t; return; }
    }
}

extern "C" int nano_gl_open(u8 *rdram, u8 *dmem, u8 *imem, u32 **regs, u8 *header, uint32_t *(*lcd_back)(void))
{
    RDRAM = rdram; DMEM = dmem; IMEM = imem;
    u32 **r = (u32 **)&REG;
    for (unsigned i = 0; i < sizeof(N64Regs) / sizeof(u32 *); ++i) r[i] = regs[i];
    CheckInterrupts = no_check_interrupts;   /* the core raises DP_INT after the task */
    lcd_back_fn = lcd_back;
    Config_LoadConfig();
    Config_LoadRomConfig(header);

    gl_ready = 0;
    int rc = egl_up();
    if (rc) return rc;
    if (!npot_scratch) npot_scratch = malloc(256 * 256 * 4);
    if (npot_scratch) gl2std_texture_npot_scratch(npot_scratch, 256 * 256 * 4);
    GLuint vs = shader(GL_VERTEX_SHADER, vs_src);
    if (!vs) return -10;
    memset(prog_ok, 0, sizeof prog_ok);
#if N64_GPU_COMBINE
    nano_gl_cmb_native = 0;
#endif
    if (!make_prog(P_C, vs, fs_c)) return -11;
    if (!make_prog(P_TC, vs, fs_tc)) return -12;
    make_prog(P_TRGB, vs, fs_trgb);
    make_prog(P_TA, vs, fs_ta);
#if N64_GPU_COMBINE
    /* only with a native plan: a software-only shader would be far slower than the fold */
    if (make_prog(P_TG, vs, fs_tg) && !(nano_gl_cmb_native & (1u << P_TG))) prog_ok[P_TG] = 0;
    if (make_prog(P_TK, vs, fs_tk) && !(nano_gl_cmb_native & (1u << P_TK))) prog_ok[P_TK] = 0;
#endif
    gs_forget();
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE); gs.cull = 0;
    glDisable(GL_BLEND); gs.blend = 0;
    glDisable(GL_DEPTH_TEST); gs.dtest = 0;
    glDepthMask(GL_TRUE); gs.dmask = 1;
    find_target();
    gs_forget();
    rec_base = gl2_egl_recoveries(); rec_frame = nano_gl_frames;
    gl2_egl_stats(&nano_gl_diag[3], &nano_gl_diag[4], &nano_gl_diag[5]);
    nano_gl_diag[6] = (uint32_t)gl2_egl_last_rc; nano_gl_diag[7] = (uint32_t)gl2_egl_last_site;
    nano_gl_diag[8] = glGetError();

    /* OGL_Start + RomOpen */
    memset(OGL.triangles.vertices, 0, sizeof OGL.triangles.vertices);
    memset(OGL.triangles.elements, 0, sizeof OGL.triangles.elements);
    OGL.triangles.num = 0;
    OGL.renderState = RS_NONE;
    OGL.renderingToTexture = false;
    OGL.screenUpdate = false;
    OGL.scaleX = OGL.scaleY = 1.0f;
    TextureCache_Init();
    __indexmap_init();
    RSP_Init();
    RDRAMSize = n64_ram_bytes;
    OGL.frame_vsync = 0; OGL.frame_dl = 0; OGL.frame_prevdl = -1; OGL.mustRenderDlist = false;
    tri_blend = 0; tri_dtest = 0; tri_dfunc = GL_ALWAYS; tri_dmask = 0; tri_cull = 0; tri_skip = 0;
    dec_cycle = 99;
    frame_draws = 0;
    sweep_tex = 0;
    if (N64_MK64_FIX) { glGenTextures(1, &sweep_tex); if (glGetError() != GL_NO_ERROR) sweep_tex = 0; }
    gl_ready = 1;
    return direct_target ? 1 : 2;
}

/* N64_FRAMESKIP 1: after a VI that showed a GL picture, the display lists until the next VI
 * that follows one of them are not run (gles2n64's own frameskip: the task ends at once with
 * the RDP interrupt, as its FullSync would raise). The game itself runs every frame; only every
 * other picture is drawn, converted and shown. 0 = every display list is drawn. */
#ifndef N64_FRAMESKIP
#define N64_FRAMESKIP 0
#endif
extern "C" { unsigned nano_gl_fs[4]; }   /* display lists run, skipped, direct-out pictures, deferred frame ends (report "fs") */
/* N64_DEFER_COLLECT: finish the frame the last swap started (before any other GL call) */
static void nano_gl_collect(void)
{
#if N64_DEFER_COLLECT
    if (!defer_pending) return;
    defer_pending = 0;
    uint32_t t0 = n64_usec();
    (void)gl2_egl_collect();   /* a fault shows as a failed read-back in swap_tail (recovered as before) */
    nano_gl_us_wait += n64_usec() - t0;
    swap_tail();
#endif
}
#if N64_FRAMESKIP
static uint8_t fs_skip, fs_any;
#endif

/* one graphics task (HLE) */
extern "C" void nano_gl_dlist(void)
{
    nano_gl_collect();
#if N64_FRAMESKIP
    if (fs_skip) {
        fs_any = 1; ++nano_gl_fs[1];
        RSP.busy = FALSE; RSP.DList++;
        *REG.MI_INTR |= MI_INTR_DP;
        CheckInterrupts();
        return;
    }
#endif
    ++nano_gl_fs[0];
    MERGE_FLUSH();
    OGL.frame_dl++;
    RSP_ProcessDList();
    MERGE_FLUSH();
    OGL.mustRenderDlist = true;
}

/* a VI: show the frame the display lists drew since the last one */
extern "C" void nano_gl_vi(void)
{
    MERGE_FLUSH();
    nano_gl_collect();
#if N64_FRAMESKIP
    if (fs_skip) { if (fs_any) fs_skip = fs_any = 0; return; }   /* the skipped frame ends at this VI */
#endif
    if (OGL.frame_prevdl == OGL.frame_dl) return;
    OGL.frame_prevdl = OGL.frame_dl;
    if (OGL.frame_dl > 0) OGL.frame_vsync++;
    if (OGL.mustRenderDlist) {
        OGL.screenUpdate = true;
#if N64_FRAMESKIP
        unsigned p = nano_gl_swaps;
        VI_UpdateScreen();
        fs_skip = nano_gl_swaps != p;   /* a picture was ended: skip the next frame */
#else
        VI_UpdateScreen();
#endif
        OGL.mustRenderDlist = false;
    }
}

extern "C" int nano_gl_direct(void) { return direct_target != 0 ? 1 + tgt_kind : 0; }
