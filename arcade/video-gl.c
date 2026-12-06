#include "video-gl.h"
#include "gl.h"
#include "../fps-hud.h"
#include "hb_sdk.h"
#include <stddef.h>
#include <string.h>
#include "hb_heap.h"

/* The MBX supports power-of-two textures. Small tiles bound upload scratch
   to 32 KiB, allow partial controller updates and handle padded GBA rows. */
enum {
    ROWS = 64,
    UI_WIDTH = 128,
    GAME_WIDTH = 256,
    PANEL_W = 240,
    PANEL_H = 432,
    UI_COLS = 2,
    UI_ROWS = 7,
    GAME_COLS = 3,
    GAME_ROWS = 4,
    GAME_SLOTS = GAME_ROWS * GAME_COLS,
    SLOTS = GAME_SLOTS + UI_COLS * UI_ROWS
};
static uint8_t plane[(PANEL_W * PANEL_H + 1) / 2];
static uint32_t palette[16];
static unsigned colors;
static bool ui_dirty[UI_ROWS * UI_COLS], ui_visible[UI_ROWS * UI_COLS];
static GLuint ui_textures[UI_ROWS * UI_COLS], game_textures[GAME_ROWS * GAME_COLS], vbo;
static union {
    uint8_t rgba[UI_WIDTH * ROWS][4];
    uint32_t pixel[UI_WIDTH * ROWS];
    uint16_t rgb[GAME_WIDTH * ROWS];
} scratch;
static int panel_w, panel_h, game_w, game_h, left, width_out, height_out;
static bool landscape, initialized, geometry_dirty;
static GLuint native_texture;
static int tile_alloc[GAME_ROWS * GAME_COLS]; /* allocated pitch per tile, 0 = none */
static int native_stride;
static bool use_native, try_native, rgba_tiles, finish_probe;
static GLenum tile_type = GL_UNSIGNED_BYTE;
static uint32_t tile_hash[GAME_ROWS * GAME_COLS];
static uint32_t game_draw_us, controls_us, finish_us, tiles_uploaded;
static const char *graphics_log;
static const char *last_upload_mode;

static bool show_fps, have_signature;
static uint32_t signature;
static fps_meter_t fps;
void arcade_gl_show_fps(bool enabled) { show_fps=enabled; }
static void fps_dot(int x,int y,uint32_t color);
static void count_picture(const uint16_t *p,int w,int h,int stride) {
    uint32_t hash=2166136261u;
    for(int y=0;y<h;++y,p+=stride) {
        for(int x=0;x<w;++x) hash=(hash^p[x])*16777619u;
    }
    if (have_signature && hash!=signature) ++fps.changes;
    have_signature=true;signature=hash;
}
/* The Nano stores RGBA bytes in little-endian order. The high and low
   source bytes contribute disjoint color bits, including the replicated bits. */
static uint32_t rgba_high[256], rgba_low[256];
static uint32_t rgba565(unsigned p) {
    unsigned r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return 0xff000000u | ((b << 3 | b >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (r << 3 | r >> 2);
}

/* Path of a file beside graphics.txt; false if it does not fit. */
static bool sibling(const char *log_path, const char *name, char *out, int size) {
    int dir = 0, n = (int)strlen(name) + 1;
    for (int i = 0; log_path[i]; ++i)
        if (log_path[i] == '/') dir = i + 1;
    if (dir + n > size) return false;
    memcpy(out, log_path, dir);
    memcpy(out + dir, name, n);
    return true;
}
static void timing_open(const char *log_path, const char *core_name);
static uint32_t tex_bytes;
static unsigned tex_uploads, tex_failures, last_gl_error;
static bool tri_no_vbo;
static unsigned tex_names(void);
void arcade_gl_select(const char *log_path, bool use_rgba_tiles, const char *core_name) {
    rgba_tiles = use_rgba_tiles;
    if (rgba_tiles && !rgba_high[0]) {
        for (unsigned i=0; i<256; ++i) {
            rgba_high[i] = rgba565(i << 8);
            rgba_low[i] = rgba565(i);
        }
    }
    graphics_log = log_path;
    last_upload_mode = NULL;
    finish_probe = false;
    tile_type = GL_UNSIGNED_BYTE;
    if (!log_path) return;
    char path[64];
    /* gl-finish.txt: read one pixel after drawing, which waits for the GPU,
       so wait_us then excludes GPU time. */
    finish_probe = sibling(log_path, "gl-finish.txt", path, sizeof(path)) && hb_fs_exists(path);
    tri_no_vbo = sibling(log_path, "gl-novbo.txt", path, sizeof(path)) && hb_fs_exists(path);
    /* gl-texture.txt holding 4444 or 5551: 16-bit GL_RGBA game tiles. */
    char mode[8] = {0};
    if (sibling(log_path, "gl-texture.txt", path, sizeof(path)) && hb_fs_read(path, mode, 4) == 4) {
        if (!memcmp(mode, "4444", 4)) tile_type = GL_UNSIGNED_SHORT_4_4_4_4;
        if (!memcmp(mode, "5551", 4)) tile_type = GL_UNSIGNED_SHORT_5_5_5_1;
    }
    memset(tile_alloc, 0, sizeof(tile_alloc));
    timing_open(log_path, core_name);
}

static void record_upload(const char *mode) {
    if (graphics_log && last_upload_mode != mode) {
        hb_fs_write(graphics_log, mode, strlen(mode));
        last_upload_mode = mode;
    }
}

static void clear(uint32_t color) {
    palette[0] = color;
    colors = 1;
    memset(plane, 0, sizeof(plane));
    memset(ui_dirty, 1, sizeof(ui_dirty));
}

static void dot(int x, int y, uint32_t color) {
    if ((unsigned)x >= (unsigned)panel_w || (unsigned)y >= (unsigned)panel_h)
        return;
    unsigned i = 0;
    while (i < colors && palette[i] != color)
        ++i;
    if (i == colors) {
        if (colors == 16)
            return; /* Each system uses at most 12 simultaneous UI colors. */
        palette[colors++] = color;
    }
    unsigned pos = y * PANEL_W + x, shift = (pos & 1) * 4;
    uint8_t *p = plane + (pos >> 1);
    if (((*p >> shift) & 15) != i) {
        *p = (uint8_t)((*p & ~(15u << shift)) | i << shift);
        ui_dirty[(y / ROWS) * UI_COLS + x / UI_WIDTH] = true;
    }
}

static void bind_texture(GLuint *id) {
    if (*id) {
        glBindTexture(GL_TEXTURE_2D, *id);
        return;
    }
    glGenTextures(1, id);
    glBindTexture(GL_TEXTURE_2D, *id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
static int extent(int remaining, int limit) { return remaining < limit ? remaining : limit; }
static int texture_width(int used) {
    int n = 1;
    while (n < used)
        n *= 2;
    return n;
}

static bool tri_active;
static void game_body(const uint16_t *pixels, int w, int h, int stride, int x, int dw, int dh, bool wide);
/* Columns, per frame: core excludes upload and includes disc; draw = game_draw
   + controls + finish, CPU time inside the frame callback; finish is the GPU
   wait, measured only when gl-finish.txt exists; wait is time outside the
   callback, including the OS buffer swap; tiles_x10 = game tiles uploaded x10.
   Device timing: microseconds accumulated per stage, logged every 10 s to
   frame-timing.txt next to the system's graphics.txt. */
static uint32_t upload_us, disc_us;
static uint32_t now_us(void) { return (uint32_t)hb_time_uptime_us(); }
static void game(const uint16_t *pixels, int w, int h, int stride, int x, int dw, int dh, bool wide) {
    uint32_t t = now_us();
    game_body(pixels, w, h, stride, x, dw, dh, wide);
    upload_us += now_us() - t;
}
static void add_time(int kind, uint32_t us) {
    if (kind == ARCADE_TIME_DISC) disc_us += us;
}
static struct {
    uint32_t start, last_end, frames, core, upload, draw, wait, disc, upload_mark, disc_mark, present_mark;
    char text[4096];
    int length;
} timing;
/* Keeps earlier sessions: loads the file, then adds a line naming the core. */
static void timing_open(const char *log_path, const char *core_name) {
    static const char header[] =
        "seconds frames fps_x10 core_us upload_us draw_us wait_us disc_us game_draw_us controls_us finish_us tiles_x10 heap_free_k heap_largest_k ps1_tex_k ps1_uploads ps1_upload_fails gl_tex_names last_gl_error\n";
    char path[64];
    timing.length = 0;
    if (sibling(log_path, "frame-timing.txt", path, sizeof(path))) {
        uint32_t n = hb_fs_read(path, timing.text, sizeof(timing.text) - 1);
        if (n >= sizeof(header) - 1 && !memcmp(timing.text, header, sizeof(header) - 1)) timing.length = (int)n;
    }
    if (!timing.length) {
        memcpy(timing.text, header, sizeof(header));
        timing.length = sizeof(header) - 1;
    }
    timing.text[timing.length] = 0;
    int keep = (int)sizeof(timing.text) - 200; /* room for the name and new lines */
    while (timing.length > keep) {
        char *header_end = strchr(timing.text, '\n') + 1, *second = strchr(header_end, '\n');
        if (!second) break;
        ++second;
        memmove(header_end, second, timing.text + timing.length - second + 1);
        timing.length -= second - header_end;
    }
    const char *name = core_name ? core_name : "?";
    int n = (int)strlen(name);
    if (n > 60) n = 60;
    memcpy(timing.text + timing.length, "# ", 2);
    memcpy(timing.text + timing.length + 2, name, n);
    timing.length += n + 2;
    /* Name the switch files that change speed, e.g. gpSP's interpreter. */
    static const char *const switches[] = {"gpsp-interpreter.txt", "gl-texture.txt", "gl-finish.txt", "gl-triangles.txt"};
    for (int i = 0; i < 4; ++i) {
        char path[96];
        int k = (int)strlen(switches[i]);
        if (sibling(log_path, switches[i], path, sizeof(path)) && hb_fs_exists(path)) {
            timing.text[timing.length++] = ' ';
            timing.text[timing.length++] = '+';
            memcpy(timing.text + timing.length, switches[i], k - 4);
            timing.length += k - 4;
        }
    }
    timing.text[timing.length++] = '\n';
    timing.text[timing.length] = 0;
}
void arcade_gl_timing(uint32_t start, uint32_t core_end, uint32_t end, bool game_running) {
    if (!game_running || !graphics_log) {
        timing.frames = timing.core = timing.upload = timing.draw = timing.wait = timing.disc = 0;
        timing.last_end = timing.start = 0;
        game_draw_us = controls_us = finish_us = tiles_uploaded = 0;
        return;
    }
    if (!timing.frames && !timing.start) timing.start = start;
    if (timing.last_end) timing.wait += start - timing.last_end;
    uint32_t up_core = timing.present_mark - timing.upload_mark, up_draw = upload_us - timing.present_mark;
    uint32_t disc = disc_us - timing.disc_mark;
    timing.upload_mark = upload_us; timing.disc_mark = disc_us;
    timing.upload += up_core + up_draw;
    timing.disc += disc;
    timing.draw += end - core_end - up_draw;
    timing.core += core_end - start - up_core;
    timing.last_end = end;
    ++timing.frames;
    if (end - timing.start < 10000000u) return;
    uint32_t n = timing.frames, elapsed = end - timing.start;
    char line[260];
    uint32_t values[19] = {end / 1000000u, n, (uint32_t)((uint64_t)n * 10000000u / elapsed), timing.core / n,
                           timing.upload / n, timing.draw / n, timing.wait / n, timing.disc / n,
                           game_draw_us / n, controls_us / n, finish_us / n, tiles_uploaded * 10 / n,
                           hb_os_heap_free() / 1024u, hb_os_heap_largest() / 1024u, tex_bytes / 1024u,
                           tex_uploads, tex_failures, tex_names(), last_gl_error};
    int len = 0;
    for (int i = 0; i < 19; ++i) {
        char digits[10];
        int d = 0;
        uint32_t v = values[i];
        do { digits[d++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (d) line[len++] = digits[--d];
        line[len++] = i == 18 ? '\n' : ' ';
    }
    line[len] = 0;
    if (timing.length + len >= (int)sizeof(timing.text)) { /* keep the header, drop the oldest line */
        char *header_end = strchr(timing.text, '\n') + 1, *second = strchr(header_end, '\n') + 1;
        memmove(header_end, second, timing.text + timing.length - second + 1);
        timing.length -= second - header_end;
    }
    if (timing.length + len < (int)sizeof(timing.text)) {
        memcpy(timing.text + timing.length, line, len + 1);
        timing.length += len;
    }
    char path[64];
    if (!sibling(graphics_log, "frame-timing.txt", path, sizeof(path))) return;
    hb_fs_write(path, timing.text, timing.length);
    timing.start = end;
    timing.frames = timing.core = timing.upload = timing.draw = timing.wait = timing.disc = 0;
    game_draw_us = controls_us = finish_us = tiles_uploaded = 0;
}
static void game_body(const uint16_t *pixels, int w, int h, int stride, int x, int dw, int dh, bool wide) {
    tri_active = false;
    if (!pixels || w <= 0 || h <= 0 || w > 320 || h > 240 || stride < w)
        return;
    if (show_fps) count_picture(pixels,w,h,stride);
    if (game_w != w || game_h != h || native_stride != stride) {
        geometry_dirty = true;
        /* NPOT textures garbled GBA on the MBX: always use power-of-two tiles. */
        try_native = false;
        native_stride = stride;
    }
    geometry_dirty |=
        game_w != w || game_h != h || left != x || width_out != dw || height_out != dh || landscape != wide;
    game_w = w;
    game_h = h;
    left = x;
    width_out = dw;
    height_out = dh;
    landscape = wide;
    /* A full native-size upload skips copying scanlines. Some ES 1.1 drivers
       require power-of-two dimensions, so select strips if the driver refuses. */
    if (try_native) {
        bind_texture(&native_texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, stride, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pixels);
        if (glGetError() == GL_NO_ERROR) {
            geometry_dirty |= !use_native;
            use_native = true;
            record_upload("OpenGL ES 1.1: native game texture\n");
            return;
        }
        try_native = false;
        use_native = false;
        geometry_dirty = true;
        glDeleteTextures(1, &native_texture);
        native_texture = 0;
    }
    int tile_width = rgba_tiles ? UI_WIDTH : GAME_WIDTH;
    for (int ty = 0; ty < h; ty += ROWS)
        for (int tx = 0; tx < w; tx += tile_width) {
            int tw = extent(w - tx, tile_width), th = extent(h - ty, ROWS), pitch = texture_width(tw);
            int slot = (ty / ROWS) * GAME_COLS + tx / tile_width;
            if (rgba_tiles) {
                /* Unchanged tiles keep their texture: no conversion, upload or driver work. */
                uint32_t hash = 2166136261u;
                for (int row = 0; row < th; ++row) {
                    const uint16_t *src = pixels + (ty + row) * stride + tx;
                    for (int col = 0; col < tw; ++col) hash = (hash ^ src[col]) * 16777619u;
                }
                if (tile_alloc[slot] == pitch && tile_hash[slot] == hash) continue;
                tile_hash[slot] = hash;
                tile_alloc[slot] = pitch;
                ++tiles_uploaded;
                bind_texture(&game_textures[slot]);
                if (tile_type != GL_UNSIGNED_BYTE) {
                    bool four = tile_type == GL_UNSIGNED_SHORT_4_4_4_4;
                    for (int row = 0; row < ROWS; ++row) {
                        const uint16_t *src = pixels + (ty + (row < th ? row : th - 1)) * stride + tx;
                        uint16_t *dst = scratch.rgb + row * pitch;
                        for (int col = 0; col < pitch; ++col) {
                            unsigned p = src[col < tw ? col : tw - 1];
                            dst[col] = four ? (uint16_t)((p >> 12) << 12 | ((p >> 7) & 15) << 8 | ((p >> 1) & 15) << 4 | 15)
                                            : (uint16_t)((p & 0xffc0) | (p & 31) << 1 | 1);
                        }
                    }
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, pitch, ROWS, 0, GL_RGBA, tile_type, scratch.rgb);
                    continue;
                }
                /* Use the same power-of-two, byte-per-component upload as the
                   controller. Fill every texel, including the partial last tile. */
                for (int row = 0; row < th; ++row) {
                    const uint16_t *src = pixels + (ty + row) * stride + tx;
                    uint32_t *dst = scratch.pixel + row * pitch;
                    for (int col = 0; col < tw; ++col) {
                        unsigned p = src[col];
                        dst[col] = rgba_high[p >> 8] | rgba_low[p & 255];
                    }
                    for (int col = tw; col < pitch; ++col) dst[col] = dst[tw - 1];
                }
                for (int row = th; row < ROWS; ++row)
                    memcpy(scratch.pixel + row * pitch, scratch.pixel + (th - 1) * pitch,
                           pitch * sizeof(uint32_t));
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, pitch, ROWS, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                             scratch.rgba);
            } else {
                bind_texture(&game_textures[slot]);
                for (int row = 0; row < th; ++row)
                    memcpy(scratch.rgb + row * pitch, pixels + (ty + row) * stride + tx, tw * sizeof(uint16_t));
                /* Allocate once, then update in place: reallocating every frame
                   makes the driver orphan and copy each texture. */
                if (tile_alloc[slot] != pitch) {
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, pitch, ROWS, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5,
                                 scratch.rgb);
                    tile_alloc[slot] = pitch;
                } else {
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, pitch, th, GL_RGB, GL_UNSIGNED_SHORT_5_6_5,
                                    scratch.rgb);
                }
            }
        }
    record_upload(glGetError() == GL_NO_ERROR ? (rgba_tiles ? "OpenGL ES 1.1: RGBA tiles\n"
                                                          : "OpenGL ES 1.1: power-of-two game textures\n")
                                              : "Game texture upload failed\n");
}
/* PS1 GL renderer: primitive batches in PS1 VRAM coordinates, drawn instead of
   the game texture. The core keeps the arrays alive until its next frame. */
#ifndef GL_ALPHA_TEST
#define GL_ALPHA_TEST 0x0BC0
#endif
static const arcade_gl_vertex_t *tri_vertices;
static const arcade_gl_batch_t *tri_batches;
static arcade_gl_texels_t *tri_texels;
static int tri_batch_count, tri_src[4], tri_out[3];
static bool tri_wide;
static GLuint tri_vbo;
/* Blocks are 32 to 256 texels square; the cache is bounded by bytes, and
   a frame converts at most UPLOADS_PER_FRAME of them (the rest draw
   untextured and catch up on later frames). */
enum { TEXTURE_CACHE = 384, TEXTURE_TEXELS = 1024 * 1024, UPLOADS_PER_FRAME = 48 };
static struct { uint32_t key, version, used, bytes, texels; GLuint name; } tex_cache[TEXTURE_CACHE];
static uint32_t tex_clock, tex_bytes;
static unsigned frame_uploads;
static void primitives(const arcade_gl_vertex_t *v, const arcade_gl_batch_t *b, int nb, arcade_gl_texels_t *texels,
                       int sx, int sy, int sw, int sh, int x, int dw, int dh, bool wide) {
    tri_vertices = v; tri_batches = b; tri_batch_count = nb; tri_texels = texels;
    tri_src[0] = sx; tri_src[1] = sy; tri_src[2] = sw > 0 ? sw : 320; tri_src[3] = sh > 0 ? sh : 240;
    tri_out[0] = x; tri_out[1] = dw; tri_out[2] = dh; tri_wide = wide;
    tri_active = true;
    game_w = 0;
}
/* Binds the cached texture for a batch, converting it from VRAM on a miss. */
/* Least recently used slot; with live set, only slots holding a texture. */
static int lru_slot(bool live) {
    int slot = -1;
    for (int i = 0; i < TEXTURE_CACHE; ++i)
        if ((!live || tex_cache[i].used) && (slot < 0 || tex_cache[i].used < tex_cache[slot].used)) slot = i;
    return slot;
}
static uint32_t tex_texels;
static unsigned tex_names(void) {
    unsigned n = 0;
    for (int i = 0; i < TEXTURE_CACHE; ++i) n += tex_cache[i].name != 0;
    return n;
}
static void evict(int i) {
    tex_bytes -= tex_cache[i].bytes;
    tex_texels -= tex_cache[i].texels;
    tex_cache[i].texels = 0;
    tex_cache[i].bytes = tex_cache[i].used = 0;
    tex_cache[i].key = ~0u;
}
/* Binds the cached texture for a batch, converting it from VRAM on a miss. */
static bool bind_page(const arcade_gl_batch_t *b) {
    uint32_t key = b->key & ARCADE_GL_TEXTURE_MASK;
    for (int i = 0; i < TEXTURE_CACHE; ++i)
        if (tex_cache[i].used && tex_cache[i].key == key && tex_cache[i].version == b->version) {
            tex_cache[i].used = ++tex_clock;
            glBindTexture(GL_TEXTURE_2D, tex_cache[i].name);
            return true;
        }
    if (frame_uploads >= UPLOADS_PER_FRAME) return false;
    ++frame_uploads;
    uint32_t started = now_us();
    int size, slot = lru_slot(false);
    const uint32_t *texels = tri_texels(key, b->version, &size);
    /* The PS1 leaves ~600 KB of heap (largest block 256 KB) and the driver
       copies each upload: send 16-bit 5551 unless a 32-bit copy clearly fits,
       and skip the texture when not even that does. */
    uint32_t largest = hb_os_heap_largest(), want = size * size;
    bool wide32 = want * 4 + 256 * 1024 <= largest;
    if (!wide32 && want * 2 + 64 * 1024 > largest) { ++tex_failures; upload_us += now_us() - started; return false; }
    if (!wide32) {
        uint16_t *out = (uint16_t *)texels; /* in place: each write lands at or before its read */
        for (uint32_t i = 0; i < want; ++i) {
            uint32_t p = texels[i];
            out[i] = (uint16_t)((p & 0xf8) << 8 | (p >> 5 & 0x7c0) | (p >> 18 & 0x3e) | (p >> 31));
        }
    }
    uint32_t bytes = want * (wide32 ? 4 : 2); /* reported in frame-timing */
    evict(slot);
    for (int i; tex_texels + want > TEXTURE_TEXELS && (i = lru_slot(true)) >= 0;) evict(i);
    if (!tex_cache[slot].name) glGenTextures(1, &tex_cache[slot].name);
    glBindTexture(GL_TEXTURE_2D, tex_cache[slot].name);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, wide32 ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT_5_5_5_1, texels);
    ++tex_uploads;
    GLenum error = glGetError();
    upload_us += now_us() - started;
    if (error != GL_NO_ERROR) {
        ++tex_failures;
        return false;
    }
    tex_cache[slot].key = key;
    tex_cache[slot].version = b->version;
    tex_cache[slot].bytes = bytes;
    tex_cache[slot].texels = want;
    tex_texels += want;
    tex_cache[slot].used = ++tex_clock;
    tex_bytes += bytes;
    return true;
}
static void draw_triangles(void) {
    if (!tri_vbo && !tri_no_vbo) glGenBuffers(1, &tri_vbo);
    /* Affine map from PS1 VRAM to clip space, including the landscape rotation. */
    float ax = tri_out[1] / (float)tri_src[2], ay = tri_out[2] / (float)tri_src[3];
    float px_x = ax, px_c = tri_out[0] - (tri_src[0] + ARCADE_GL_ORIGIN) * ax;  /* panel x before rotation */
    float py_y = ay, py_c = -(tri_src[1] + ARCADE_GL_ORIGIN) * ay;              /* panel y before rotation */
    GLfloat m[16] = {0};
    m[10] = 1; m[15] = 1;
    float sxn = 2.0f / panel_w, syn = -2.0f / panel_h;
    if (tri_wide) { /* rotated: X = panel_w - y, Y = x */
        m[1] = px_x * syn; m[13] = px_c * syn + 1;
        m[4] = -py_y * sxn; m[12] = (panel_w - py_c) * sxn - 1;
    } else {
        m[0] = px_x * sxn; m[12] = px_c * sxn - 1;
        m[5] = py_y * syn; m[13] = py_c * syn + 1;
    }
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(m);
    frame_uploads = 0;
    int count = 0;
    for (int i = 0; i < tri_batch_count; ++i)
        if (tri_batches[i].first + tri_batches[i].count > count) count = tri_batches[i].first + tri_batches[i].count;
    glEnableClientState(GL_COLOR_ARRAY);
    /* gl-novbo.txt: draw from client memory (tests a driver buffer leak). */
    const char *vbase = 0;
    if (tri_no_vbo) {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        vbase = (const char *)tri_vertices;
    } else {
        glBindBuffer(GL_ARRAY_BUFFER, tri_vbo);
        glBufferData(GL_ARRAY_BUFFER, count * sizeof(arcade_gl_vertex_t), tri_vertices, GL_DYNAMIC_DRAW);
    }
    glVertexPointer(2, GL_SHORT, sizeof(arcade_gl_vertex_t), vbase);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(arcade_gl_vertex_t), vbase + 4);
    glTexCoordPointer(2, GL_SHORT, sizeof(arcade_gl_vertex_t), vbase + 8);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glAlphaFunc(GL_GREATER, 0);
    for (int i = 0; i < tri_batch_count; ++i) {
        const arcade_gl_batch_t *b = &tri_batches[i];
        bool textured = (b->key & ARCADE_GL_TEXTURED) && bind_page(b);
        if (textured) {
            float scale = 1.0f / (256 >> (b->version >> 30)); /* block size code */
            glMatrixMode(GL_TEXTURE);
            glLoadIdentity();
            glScalef(scale, scale, 1);
            glMatrixMode(GL_MODELVIEW);
            glEnable(GL_TEXTURE_2D); glEnable(GL_ALPHA_TEST);
        }
        else { glDisable(GL_TEXTURE_2D); glDisable(GL_ALPHA_TEST); }
        if (b->key & ARCADE_GL_SEMI) {
            static const GLenum blend[4][2] = {
                {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA}, /* alpha 1/2 */
                {GL_ONE, GL_ONE},
                {GL_ZERO, GL_ONE_MINUS_SRC_COLOR},       /* B*(1-F): no subtract in GL ES 1.1 */
                {GL_SRC_ALPHA, GL_ONE},                  /* alpha 1/4 */
            };
            unsigned mode = b->key >> ARCADE_GL_MODE_SHIFT & 3;
            glEnable(GL_BLEND);
            glBlendFunc(blend[mode][0], blend[mode][1]);
        } else {
            glDisable(GL_BLEND);
        }
        glDrawArrays(GL_TRIANGLES, b->first, b->count);
    }
    GLenum gl_err = glGetError();
    if (gl_err != GL_NO_ERROR) last_gl_error = gl_err;
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glDisableClientState(GL_COLOR_ARRAY);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof(0, panel_w, panel_h, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexPointer(2, GL_FLOAT, 4 * sizeof(GLfloat), 0);
    glTexCoordPointer(2, GL_FLOAT, 4 * sizeof(GLfloat), (const void *)(2 * sizeof(GLfloat)));
}
const arcade_video_t arcade_gl = {clear, dot, game, .primitives = primitives, .add_time = add_time};
void arcade_gl_menu(void) {
    fps=(fps_meter_t){0}; have_signature=false;
    game_w = 0;
    tri_active = false;
    use_native = false;
    /* The picker runs inside the view callback, where driver objects are valid. */
    if (native_texture) {
        glDeleteTextures(1, &native_texture);
        native_texture = 0;
    }
    glDeleteTextures(GAME_SLOTS, game_textures);
    memset(tile_alloc, 0, sizeof(tile_alloc));
    memset(tile_hash, 0, sizeof(tile_hash));
    memset(game_textures, 0, sizeof(game_textures));
    geometry_dirty = true;
    clear(0);
}

void arcade_gl_frame(int width, int height) {
    geometry_dirty |= panel_w != width || panel_h != height;
    panel_w = width;
    panel_h = height;
    if (!initialized) {
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, SLOTS * 16 * sizeof(GLfloat), NULL, GL_DYNAMIC_DRAW);
        clear(0xff000000);
        initialized = true;
    }
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof(0, width, height, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glVertexPointer(2, GL_FLOAT, 4 * sizeof(GLfloat), 0);
    glTexCoordPointer(2, GL_FLOAT, 4 * sizeof(GLfloat), (const void *)(2 * sizeof(GLfloat)));
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
}

static void geometry(int slot, float x, float y, float right, float bottom, int tw, int th, int pitch,
                     int texture_height, bool rotate) {
    float u = tw / (float)pitch, v = th / (float)texture_height;
    GLfloat verts[4][4] = {{x, y, 0, 0}, {right, y, u, 0}, {x, bottom, 0, v}, {right, bottom, u, v}};
    if (rotate)
        for (int i = 0; i < 4; ++i) {
            float old_x = verts[i][0];
            verts[i][0] = panel_w - verts[i][1];
            verts[i][1] = old_x;
        }
    glBufferSubData(GL_ARRAY_BUFFER, slot * sizeof(verts), sizeof(verts), verts);
}
static void draw(int slot, GLuint texture) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glDrawArrays(GL_TRIANGLE_STRIP, slot * 4, 4);
}

static void update_ui(int tx, int ty, int tw, int th, int tile) {
    ui_visible[tile] = false;
    for (int y = 0; y < th; ++y)
        for (int x = 0; x < tw; ++x) {
            unsigned pos = (ty + y) * PANEL_W + tx + x;
            uint32_t c = palette[(plane[pos >> 1] >> ((pos & 1) * 4)) & 15];
            uint8_t *p = scratch.rgba[y * UI_WIDTH + x];
            p[0] = c >> 16;
            p[1] = c >> 8;
            p[2] = c;
            p[3] = c >> 24;
            ui_visible[tile] |= p[3] != 0;
        }
    if (ui_visible[tile]) {
        bind_texture(&ui_textures[tile]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, UI_WIDTH, ROWS, 0, GL_RGBA, GL_UNSIGNED_BYTE, scratch.rgba);
    } else if (ui_textures[tile]) {
        glDeleteTextures(1, &ui_textures[tile]);
        ui_textures[tile] = 0;
    }
    ui_dirty[tile] = false;
}

static void fps_dot(int x,int y,uint32_t color) {
    if (landscape) dot(panel_w-1-y,x,color); else dot(x,y,color);
}
void arcade_gl_present(void) {
    timing.present_mark = upload_us;
    if (show_fps && game_w) {
        fps_tick(&fps,hb_time_uptime_us());
        fps_number(fps.value,42,5,fps_dot);
    }
    uint32_t t0 = now_us();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    if (tri_active && tri_batch_count > 0) draw_triangles();
    if (game_w && use_native) {
        if (geometry_dirty)
            geometry(0, left, 0, left + width_out, height_out, game_w, game_h, native_stride, game_h,
                     landscape);
        draw(0, native_texture);
    }
    int tile_width = rgba_tiles ? UI_WIDTH : GAME_WIDTH;
    for (int y = 0; !use_native && game_w && y < game_h; y += ROWS)
        for (int x = 0; x < game_w; x += tile_width) {
            int tw = extent(game_w - x, tile_width), th = extent(game_h - y, ROWS),
                slot = (y / ROWS) * GAME_COLS + x / tile_width;
            if (geometry_dirty) {
                float sx = width_out / (float)game_w, sy = height_out / (float)game_h;
                geometry(slot, left + x * sx, y * sy, left + (x + tw) * sx, (y + th) * sy, tw, th,
                         texture_width(tw), ROWS, landscape);
            }
            draw(slot, game_textures[slot]);
        }
    uint32_t t1 = now_us();
    arcade_gl_controls();
    uint32_t t2 = now_us();
    game_draw_us += t1 - t0;
    controls_us += t2 - t1;
    if (finish_probe) {
        uint8_t pixel[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        finish_us += now_us() - t2;
    }
}

void arcade_gl_controls(void) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (int y = 0; y < panel_h; y += ROWS)
        for (int x = 0; x < panel_w; x += UI_WIDTH) {
            int tw = extent(panel_w - x, UI_WIDTH), th = extent(panel_h - y, ROWS),
                tile = (y / ROWS) * UI_COLS + x / UI_WIDTH;
            if (geometry_dirty)
                geometry(GAME_SLOTS + tile, x, y, x + tw, y + th, tw, th, UI_WIDTH, ROWS, false);
            if (ui_dirty[tile])
                update_ui(x, y, tw, th, tile);
            if (ui_visible[tile])
                draw(GAME_SLOTS + tile, ui_textures[tile]);
        }
    geometry_dirty = false;
}
