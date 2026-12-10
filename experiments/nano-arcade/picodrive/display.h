#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Same pad bits as the Gwenesis entry, so the shared touch layout is unchanged. */
enum { GEN_UP = 1, GEN_DOWN = 2, GEN_LEFT = 4, GEN_RIGHT = 8, GEN_B = 16, GEN_C = 32, GEN_A = 64, GEN_START = 128 };
typedef struct {
    int x, y;
} Point;
void nano_display(uint32_t *pixels, int native_width, int native_height, bool landscape);
bool nano_landscape(void);
void nano_controls(uint8_t held);
void nano_message(const char *first, const char *second);
uint8_t nano_input(const Point *native_points, int count, bool *turn);
void nano_present(const uint16_t *pixels, unsigned width, unsigned height, unsigned stride);
