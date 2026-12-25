/* Host check: nano_fdiv (gpu_unai.h, NANO_UNAI_FASTDIV) equals C `/` for every dividend |n| < 2^21 and every divisor 1..2047 (both signs). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef int32_t s32; typedef uint32_t u32; typedef uint64_t u64;
#define NANO_FDIV_MAXD 2048u
#define NANO_FDIV_MAXN (1u << 21)
static u32 recip[NANO_FDIV_MAXD];
static inline s32 nano_fdiv(s32 n, s32 d)
{
	u32 un = n < 0 ? -(u32)n : (u32)n, ud = d < 0 ? -(u32)d : (u32)d;
	if (un < NANO_FDIV_MAXN && ud - 1u < NANO_FDIV_MAXD - 1u) {
		u32 q = ud == 1 ? un : (u32)(((u64)un * recip[ud]) >> 32);
		return ((n ^ d) < 0) ? -(s32)q : (s32)q;
	}
	return n / d;
}
int main(void)
{
	for (u32 d = 2; d < NANO_FDIV_MAXD; d++) recip[d] = (u32)(((1ull << 32) + d - 1) / d);
	u64 bad = 0, tested = 0;
	for (s32 d = -2047; d <= 2047; d++) {
		if (!d) continue;
		for (s32 n = -(s32)NANO_FDIV_MAXN + 1; n < (s32)NANO_FDIV_MAXN; n++) {
			tested++;
			if (nano_fdiv(n, d) != n / d) { if (bad++ < 5) printf("BAD %d / %d: %d vs %d\n", n, d, nano_fdiv(n, d), n / d); }
		}
	}
	/* outside the fast range and the edges fall back to the real divide */
	s32 edge[] = { 0x7fffffff, -0x7fffffff - 1, 1 << 21, -(1 << 21), (1 << 21) - 1, -(1 << 21) + 1 };
	for (int i = 0; i < 6; i++) for (s32 d = -2049; d <= 2049; d++) if (d) { tested++; if (nano_fdiv(edge[i], d) != edge[i] / d && !(edge[i] == -0x7fffffff - 1 && d == -1)) bad++; }
	printf("%llu cases, %llu wrong\n", (unsigned long long)tested, (unsigned long long)bad);
	return bad != 0;
}
