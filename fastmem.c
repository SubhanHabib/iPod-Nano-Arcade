/* Word-at-a-time memcpy and memset. The SDK's weak versions copy one byte
   per loop (29 MB/s on the Nano 7G for memcpy, against ~250 MB/s for plain
   word stores); every core links these instead. */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define NO_LIBCALL __attribute__((optimize("no-tree-loop-distribute-patterns")))

/* A core can clear this (e.g. from a no-fastmem.txt switch) to fall back to
   plain byte loops, the SDK's old behaviour. */
bool nano_fastmem = true;

NO_LIBCALL void *memcpy(void *restrict dst, const void *restrict src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (!nano_fastmem) {
        while (n--) *d++ = *s++;
        return dst;
    }
    if ((((uintptr_t)d ^ (uintptr_t)s) & 3) == 0) {
        while (n && ((uintptr_t)d & 3)) { *d++ = *s++; --n; }
        uint32_t *dw = (uint32_t *)d;
        const uint32_t *sw = (const uint32_t *)s;
        for (; n >= 32; n -= 32, dw += 8, sw += 8) {
            uint32_t a = sw[0], b = sw[1], c = sw[2], e = sw[3], f = sw[4], g = sw[5], h = sw[6], i = sw[7];
            dw[0] = a; dw[1] = b; dw[2] = c; dw[3] = e; dw[4] = f; dw[5] = g; dw[6] = h; dw[7] = i;
        }
        for (; n >= 4; n -= 4) *dw++ = *sw++;
        d = (uint8_t *)dw;
        s = (const uint8_t *)sw;
    } else if ((((uintptr_t)d ^ (uintptr_t)s) & 1) == 0) {
        if (n && ((uintptr_t)d & 1)) { *d++ = *s++; --n; }
        uint16_t *dh = (uint16_t *)d;
        const uint16_t *sh = (const uint16_t *)s;
        for (; n >= 8; n -= 8, dh += 4, sh += 4) { dh[0] = sh[0]; dh[1] = sh[1]; dh[2] = sh[2]; dh[3] = sh[3]; }
        for (; n >= 2; n -= 2) *dh++ = *sh++;
        d = (uint8_t *)dh;
        s = (const uint8_t *)sh;
    } else {
        for (; n >= 4; n -= 4, d += 4, s += 4) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
    }
    while (n--) *d++ = *s++;
    return dst;
}

NO_LIBCALL void *memset(void *dst, int value, size_t n) {
    uint8_t *d = dst, v = (uint8_t)value;
    if (!nano_fastmem) {
        while (n--) *d++ = v;
        return dst;
    }
    while (n && ((uintptr_t)d & 3)) { *d++ = v; --n; }
    uint32_t w = v * 0x01010101u, *dw = (uint32_t *)d;
    for (; n >= 32; n -= 32, dw += 8) { dw[0] = w; dw[1] = w; dw[2] = w; dw[3] = w; dw[4] = w; dw[5] = w; dw[6] = w; dw[7] = w; }
    for (; n >= 4; n -= 4) *dw++ = w;
    d = (uint8_t *)dw;
    while (n--) *d++ = v;
    return dst;
}
