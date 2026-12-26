/* The 240x160 -> 360x240 (x1.5) picture blit, rotated for the landscape framebuffer. Included by gba_main.c and by
 * tools/insncount/gbablit_test.c (which checks that both give the same pixels). Needs OX, col_src[360], row_src[240].
 * blit_ref is the original. blit_fast (GBA_FAST_BLIT=1, off by default) gives the same pixels with 2.25x fewer
 * colour conversions: output columns 3k and 3k+1 come from the same source column (copied), and output rows
 * 3j and 3j+1 from the same source row, because col_src[i] = row_src[i] = i * 2 / 3. */
static void blit_ref(uint32_t *fb, const uint16_t *src) {
    for (unsigned ox = 0; ox < 360; ++ox) {
        uint32_t *out = fb + (OX + ox) * 240 + 239;   /* y = 0 */
        const uint16_t *s = src + col_src[ox];
        for (unsigned oy = 0; oy < 240; ++oy) {
            uint32_t p = s[row_src[oy] * 240u];
            uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
            *out-- = 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
        }
    }
}

static uint32_t cv_r[32], cv_g[64], cv_b[32];
static void blit_fast(uint32_t *fb, const uint16_t *src) {
    if (!cv_r[31]) {
        for (uint32_t r = 0; r < 32; ++r) cv_r[r] = 0xff000000u | (r << 19 | (r >> 2) << 16);
        for (uint32_t g = 0; g < 64; ++g) cv_g[g] = g << 10 | (g >> 4) << 8;
        for (uint32_t b = 0; b < 32; ++b) cv_b[b] = b << 3 | b >> 2;
    }
    for (unsigned k = 0; k < 120; ++k) {
        for (unsigned half = 0; half < 2; ++half) {                  /* source columns 2k and 2k+1 */
            uint32_t *col = fb + (OX + 3 * k + (half ? 2 : 0)) * 240;
            const uint16_t *s = src + 2 * k + half;
            uint32_t *o = col + 239;
            for (unsigned j = 0; j < 80; ++j) {
                uint32_t p = s[0], q = s[240];
                uint32_t a = cv_r[p >> 11] | cv_g[(p >> 5) & 63u] | cv_b[p & 31u];
                uint32_t c = cv_r[q >> 11] | cv_g[(q >> 5) & 63u] | cv_b[q & 31u];
                o[0] = a; o[-1] = a; o[-2] = c;
                o -= 3; s += 480;
            }
            if (!half) {                                             /* column 3k+1 = column 3k */
                uint32_t *d = col + 240;
                for (unsigned i = 0; i < 240; i += 4) { uint32_t w0 = col[i], w1 = col[i + 1], w2 = col[i + 2], w3 = col[i + 3]; d[i] = w0; d[i + 1] = w1; d[i + 2] = w2; d[i + 3] = w3; }
            }
        }
    }
}
#if GBA_FAST_BLIT
#define blit blit_fast
#else
#define blit blit_ref
#endif
