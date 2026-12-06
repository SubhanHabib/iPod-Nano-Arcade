/* C1 needs truncation toward zero at each scanline. Most edges have a small
   denominator and fit in 32 unsigned bits. The multiply-high gives the exact
   quotient or one less, which the remainder check corrects. */
static inline int nano_lerp(int a, int b, int numerator, int denominator) {
    if (!numerator || a == b) return a;
    int64_t product = ((int64_t)b - a) * numerator;
    unsigned d = denominator < 0 ? 0u - (unsigned)denominator : (unsigned)denominator;
    uint64_t magnitude = product < 0 ? 0ull - (uint64_t)product : (uint64_t)product;
    if (d > 256 || magnitude > UINT32_MAX)
        return a + product / denominator;
    uint32_t m = (uint32_t)magnitude;
    uint32_t q = m;
    if (d != 1) {
        q = ((uint64_t)m * nano_reciprocal[d]) >> 32;
        q += m - q * d >= d;
    }
    return (int)((product < 0) != (denominator < 0) ? (unsigned)a - q : (unsigned)a + q);
}
