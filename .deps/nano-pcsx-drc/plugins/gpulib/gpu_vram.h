/* PS1 VRAM row pitch (NanoOS).
 *
 * VRAM is 1024x512 16-bit pixels. With rows exactly 2048 bytes apart, a
 * texture column (same x, rows y, y+1, ...) maps to only a few sets of a
 * 4-way L1 D-cache, so textured drawing keeps evicting its own texels.
 * NANO_VRAM_PAD=1 stores each row 1024+32 pixels (2112 bytes) apart: the 64
 * spare bytes after each row are never shown or read as pixels, and the
 * rows spread over all cache sets (host cache model, Crash in-level: 3.2x
 * fewer misses with a 32 KB cache).
 *
 * Everything that addresses VRAM by row goes through VRAM_PITCH (pixels) or
 * VRAM_PITCH_B (bytes): gpulib, gpu_unai (C and gpu_arm.S), the libretro
 * scan-out, save states (stored unpadded, as before) and the NanoOS MBX
 * renderer (reads gpulib_vram_pitch at run time).
 *
 * Fallback: set NANO_VRAM_PAD to 0 here (or -DNANO_VRAM_PAD=0) and rebuild
 * the library; the layout is then exactly upstream's.
 *
 * Only #defines: gpu_arm.S includes this file too.
 */
#ifndef GPU_VRAM_H
#define GPU_VRAM_H

#ifndef NANO_VRAM_PAD
#define NANO_VRAM_PAD 1
#endif

#if NANO_VRAM_PAD
#define VRAM_PITCH   1056      /* pixels per row: 1024 + 32 */
#else
#define VRAM_PITCH   1024
#endif
#define VRAM_PITCH_B (VRAM_PITCH * 2)   /* bytes per row */

/* VRAM pixel offset of (x, y) */
#define VRAM_OFS(x, y) ((y) * VRAM_PITCH + (x))

/* A row offset that is r << k with k >= 5 and the low k bits clear (r * 1024
 * pixels, or r * 2048 bytes), converted to the padded pitch: r * 1024 + r * 32
 * is (r << 10) + (r << 5). */
#if NANO_VRAM_PAD
#define VRAM_ROWADJ(o) ((o) + ((o) >> 5))
#else
#define VRAM_ROWADJ(o) (o)
#endif

#endif
