/* NanoOS build switches for gpu_unai (C and gpu_arm.S include this; only #defines). */
#ifndef GPU_UNAI_NANO_H
#define GPU_UNAI_NANO_H

/* ARM asm for gouraud-lit textured spans that ran in C before: 8bpp CLUT
 * (opaque, semi-transparency modes 0 and 1) and 4bpp CLUT with mode 0, with
 * and without dither. Output equals the C template (QEMU unit test, random
 * spans). Crash in-level: 8bpp gouraud is ~12% of drawn pixels, 4bpp mode 0
 * ~6%. 0 = the C template as before. */
#ifndef NANO_UNAI_ASM_G8
#define NANO_UNAI_ASM_G8 1
#endif

/* 1 = reciprocal table for the small-divisor polygon divides (see gpu_unai.h). Same output; off by default
 * until it has been timed on the iPod. */
#ifndef NANO_UNAI_FASTDIV
#define NANO_UNAI_FASTDIV 0
#endif

#endif
