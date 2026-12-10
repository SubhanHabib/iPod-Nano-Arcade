/* Host-side preview of the game kit's real drawing code: renders frames into a 240x432
 * panel buffer exactly as on the iPod and writes PNGs as the player sees them
 * (landscape 432x240 with Home on the right, portrait 240x432 with Home at the bottom).
 *   cc -O1 -DAP_NO_CLKCON -I../../NanoOS/sdk/include -I../../NanoOS/src preview.c -lz -o preview
 *   ./preview OUTDIR [ps1.ppm 320x240] [gba.ppm 240x160] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "../gamekit.h"

static uint32_t fb[240 * 432];

static void png(const char *path, int portrait) {
    int w = portrait ? 240 : 432, h = portrait ? 432 : 240;
    size_t raw_n = (size_t)h * (1 + w * 3);
    unsigned char *raw = malloc(raw_n), *q = raw;
    for (int y = 0; y < h; ++y) {
        *q++ = 0;
        for (int x = 0; x < w; ++x) {
            uint32_t c = portrait ? fb[y * 240 + x] : fb[x * 240 + 239 - y];
            *q++ = c >> 16; *q++ = c >> 8; *q++ = c;
        }
    }
    uLongf zn = compressBound(raw_n);
    unsigned char *z = malloc(zn);
    compress2(z, &zn, raw, raw_n, 9);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    #define CHUNK(type, data, n) do { unsigned char hd[8]; uint32_t n_ = (uint32_t)(n); \
        hd[0] = n_ >> 24; hd[1] = n_ >> 16; hd[2] = n_ >> 8; hd[3] = n_; memcpy(hd + 4, type, 4); fwrite(hd, 1, 8, f); \
        if (n_) fwrite(data, 1, n_, f); uLong crc = crc32(0, hd + 4, 4); if (n_) crc = crc32(crc, (const Bytef *)(data), n_); \
        unsigned char cr[4] = {crc >> 24, crc >> 16, crc >> 8, crc}; fwrite(cr, 1, 4, f); } while (0)
    unsigned char ih[13] = {w >> 24, w >> 16, w >> 8, w, h >> 24, h >> 16, h >> 8, h, 8, 2, 0, 0, 0};
    CHUNK("IHDR", ih, 13);
    CHUNK("IDAT", z, zn);
    CHUNK("IEND", "", 0);
    fclose(f); free(raw); free(z);
    printf("%s\n", path);
}

/* a picture: a PPM (P6) if given, else a test card */
static void load(uint16_t *px, int w, int h, const char *path) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    int pw, ph, mx;
    if (f && fscanf(f, "P6 %d %d %d", &pw, &ph, &mx) == 3 && fgetc(f) && pw >= w && ph >= h) {
        unsigned char *b = malloc((size_t)pw * ph * 3);
        fread(b, 3, (size_t)pw * ph, f);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            unsigned char *p = b + ((size_t)(y * ph / h) * pw + x * pw / w) * 3;
            px[y * w + x] = (uint16_t)((p[0] >> 3) << 11 | (p[1] >> 2) << 5 | p[2] >> 3);
        }
        free(b); fclose(f); return;
    }
    if (f) fclose(f);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        int r, g, b;
        if (y < h / 2) { r = 40 + y * 120 / h; g = 90 + y * 200 / h; b = 230; }               /* sky */
        else { r = 30 + (x * 7 + y * 3) % 40; g = 120 + (y * 2) % 50; b = 40; }               /* grass */
        int road = abs(x - w / 2) < (y - h / 2) * w / h && y >= h / 2;
        if (road) { r = g = b = 90 + ((y / 8) & 1) * 20; if (abs(x - w / 2) < 2 && (y / 10) & 1) r = g = b = 240; }
        if (y < 18 && x > 8 && x < 120) { r = g = b = (x / 6 + y / 6) & 1 ? 250 : 30; }      /* a score line */
        px[y * w + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
    }
}

static uint16_t ps1[320 * 240], gba[240 * 160];
static uint32_t ps1_base(int x, int y) {
    if ((unsigned)(x - 56) >= 320u) return 0xff000000u;
    uint32_t p = ps1[y * 320 + x - 56];
    return GK_565(p);
}
static void ps1_landscape_blit(void) {   /* ps1_main.c: 320x240 at x 56 */
    for (int x = 0; x < 320; ++x) for (int y = 0; y < 240; ++y) { uint32_t p = ps1[y * 320 + x]; fb[(56 + x) * 240 + 239 - y] = GK_565(p); }
}

static void preview_debug(int on) { (void)on; }
int nano_tilt(int16_t *x, int16_t *y, int16_t *z) { (void)x; (void)y; (void)z; return -2; }   /* host: no sensor */
int main(int argc, char **argv) {
    const char *out = argc > 1 ? argv[1] : ".";
    char path[1024];
    load(ps1, 320, 240, argc > 2 ? argv[2] : NULL);
    load(gba, 240, 160, argc > 3 ? argv[3] : NULL);
    gk_init(NULL, "PlayStation", NULL);
    ap_layout_ps1(&gk.land, 1, 2, 4, 8, 128, 32, 16, 64, 256, 512, 1024, 2048, 4096, 8192);
    ap_layout_ps1_portrait(&gk.port, 1, 2, 4, 8, 128, 32, 16, 64, 256, 512, 1024, 2048, 4096, 8192);

    /* PS1 landscape: as ps1_main.c draws it, plus the menu button */
    memset(fb, 0x55, sizeof fb);
    ps1_landscape_blit();
    ap_clear_outside(fb, 56, 0, 320, 240);
    gk_controls(fb, 16, ps1_base);   /* cross held */
    gk_hud(fb, 30, 100);
    snprintf(path, sizeof path, "%s/ps1-landscape.png", out); png(path, 0);

    /* PS1 portrait */
    gk.portrait = 1; gk_set_portrait_picture(0, 180);
    memset(fb, 0x55, sizeof fb);
    gk_blit_p43(fb, ps1, 320, 0, 180);
    gk_controls(fb, 16, 0);
    gk_hud(fb, 30, 100);
    snprintf(path, sizeof path, "%s/ps1-portrait.png", out); png(path, 1);

    /* menu, both orientations, and with a row pressed (PS1 lists Debug info) */
    gk.on_debug = preview_debug;
    gk_menu_draw(fb, -1); snprintf(path, sizeof path, "%s/menu-portrait.png", out); png(path, 1);
    gk.portrait = 0;
    gk_menu_draw(fb, -1); snprintf(path, sizeof path, "%s/menu-landscape.png", out); png(path, 0);
    gk_menu_draw(fb, 1); snprintf(path, sizeof path, "%s/menu-landscape-pressed.png", out); png(path, 0);

    /* GBA portrait */
    gk_init(NULL, "Game Boy Advance", NULL);
    gk.portrait = 0; gk_menu_draw(fb, -1); snprintf(path, sizeof path, "%s/menu-landscape-gba.png", out); png(path, 0);
    gk.portrait = 1; gk_menu_draw(fb, -1); snprintf(path, sizeof path, "%s/menu-portrait-gba.png", out); png(path, 1);
    ap_layout_gba(&gk.land, 1, 2, 4, 8, 32, 16, 512, 256, 64, 128);
    ap_layout_gba_portrait(&gk.port, 1, 2, 4, 8, 32, 16, 512, 256, 64, 128);
    gk.portrait = 1; gk_set_portrait_picture(0, 160);
    memset(fb, 0x55, sizeof fb);
    gk_blit_p11(fb, gba, 240, 0, 160);
    gk_controls(fb, 0, 0);
    gk_hud(fb, 60, 100);
    snprintf(path, sizeof path, "%s/gba-portrait.png", out); png(path, 1);

    /* Genesis portrait (320x224 in a 320x240 buffer) and landscape */
    gk_init(NULL, "Genesis", NULL);
    ap_layout_md(&gk.land, 1, 2, 4, 8, 64, 16, 32, 128);
    ap_layout_md_portrait(&gk.port, 1, 2, 4, 8, 64, 16, 32, 128);
    gk.portrait = 1; gk_set_portrait_picture(6, 168);
    memset(fb, 0x55, sizeof fb);
    gk_blit_p43(fb, ps1, 320, 6, 168);
    gk_controls(fb, 0, 0);
    gk_hud(fb, 60, 100);
    snprintf(path, sizeof path, "%s/genesis-portrait.png", out); png(path, 1);
    gk.portrait = 0;
    memset(fb, 0x55, sizeof fb);
    ps1_landscape_blit();
    ap_clear_outside(fb, 56, 8, 320, 224);
    gk_controls(fb, 0, ps1_base);
    gk_hud(fb, 60, 100);
    snprintf(path, sizeof path, "%s/genesis-landscape.png", out); png(path, 0);

    /* GBA landscape */
    gk_init(NULL, "Game Boy Advance", NULL);
    ap_layout_gba(&gk.land, 1, 2, 4, 8, 32, 16, 512, 256, 64, 128);
    memset(fb, 0x55, sizeof fb);
    for (int x = 0; x < 360; ++x) for (int y = 0; y < 240; ++y) { uint32_t p = gba[(y * 2 / 3) * 240 + x * 2 / 3]; fb[(36 + x) * 240 + 239 - y] = GK_565(p); }
    ap_clear_outside(fb, 36, 0, 360, 240);
    gk_controls(fb, 0, 0);
    gk_hud(fb, 60, 100);
    snprintf(path, sizeof path, "%s/gba-landscape.png", out); png(path, 0);
    return 0;
}
