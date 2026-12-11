/* The start screen's fixed part: the app's tile, the joystick and "Arcade" on BG. Shared by
 * the front end (start_screen) and tools/mksplash.c, which turns it into the splash the
 * launcher and the kernel show before the front end runs, so all three stages look the same. */
#pragma once
#include "ui.h"
#define START_BG 0x0b0b0du
#define START_TILE 0x1c1c1fu
#define START_BAR_Y 330                     /* bar: x 40..200, 5 rows, track 0x353537, fill white */
#define START_ART_Y0 128                    /* rows the art covers (the splash keeps only these) */
#define START_ART_Y1 288
static void start_art(void) {
    rrect(72, 132, 168, 228, 24, START_TILE);
    const ar_art *a = sil_cover[SIL_JOY];
    sil(a, 120 - a->w / 2, 180 - a->h / 2);
    text_c(&F30B, 120, 228 + 16 - 4, "Arcade", 0xffffff, 0);
}
