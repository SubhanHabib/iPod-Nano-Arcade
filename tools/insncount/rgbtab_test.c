/* Host check: the three-table RGB565 -> XRGB8888 conversion (GBA_FAST_BLIT, SNES_FAST_BLIT) equals the formula for all 65536 values.
 *   cc -O2 -o /tmp/rgbtab_test tools/insncount/rgbtab_test.c && /tmp/rgbtab_test */
#include <stdint.h>
#include <stdio.h>
static uint32_t cv_r[32], cv_g[64], cv_b[32];
int main(void) {
    for (uint32_t r = 0; r < 32; ++r) cv_r[r] = 0xff000000u | (r << 19 | (r >> 2) << 16);
    for (uint32_t g = 0; g < 64; ++g) cv_g[g] = g << 10 | (g >> 4) << 8;
    for (uint32_t b = 0; b < 32; ++b) cv_b[b] = b << 3 | b >> 2;
    for (uint32_t p = 0; p < 65536; ++p) {
        uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
        uint32_t ref = 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
        if ((cv_r[p >> 11] | cv_g[(p >> 5) & 63u] | cv_b[p & 31u]) != ref) { printf("DIFFERENT at %04x\n", p); return 1; }
    }
    puts("identical for all 65536 values");
    return 0;
}
