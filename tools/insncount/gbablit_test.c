/* Host check: GBA blit_fast gives exactly the pixels of blit_ref.
 *   cc -O2 -I.deps/gba-nanoos/src -o /tmp/gbablit_test tools/insncount/gbablit_test.c && /tmp/gbablit_test */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OX 36
static uint16_t col_src[360];
static uint16_t row_src[240];
#include "gba_blit.h"
int main(void) {
    for (unsigned i = 0; i < 360; ++i) col_src[i] = (uint16_t)(i * 2 / 3);     /* as in gba_main.c */
    for (unsigned i = 0; i < 240; ++i) row_src[i] = (uint16_t)(i * 2 / 3);
    static uint16_t src[240 * 160]; static uint32_t a[432 * 240], b[432 * 240];
    srand(1);
    for (int t = 0; t < 40; ++t) {
        for (unsigned i = 0; i < 240 * 160; ++i) src[i] = t == 0 ? (uint16_t)i : t == 1 ? 0xffff : t == 2 ? 0 : (uint16_t)(rand() ^ rand() << 8);
        memset(a, 0x5a, sizeof a); memset(b, 0x5a, sizeof b);
        blit_ref(a, src); blit_fast(b, src);
        if (memcmp(a, b, sizeof a)) { printf("DIFFERENT (round %d)\n", t); return 1; }
    }
    puts("identical: 40 rounds, every pixel and the untouched border");
    return 0;
}
