/* NES app copy of nano-ui (adds UI_NES). Shared NanoOS emulator UI: an iPod-style touch list (like the Arcade menu),
 * a loading card and the in-game FPS / speed counter. Landscape 432x240. */
#pragma once
#include <stdint.h>
#include "nano_app.h"
enum { UI_GBA, UI_PS1, UI_GENESIS, UI_NES };
void ui_init(const struct nanoos_api *api, int system);
/* rows: name and optional right-hand detail (may be NULL). Returns the tapped
 * row, or -1 when Home is pressed. */
int ui_menu(const char *title, const char *const *names, const char *const *details, int count);
void ui_message(const char *title, const char *line1, const char *line2);
/* a page of small text lines under the title bar; the last line drawn in color */
void ui_lines(const char *title, const char *const *lines, int n, uint32_t color);
/* Counter pill at the bottom centre of fb. fps and speed are per second. */
void ui_hud(uint32_t *fb, unsigned fps, unsigned speed_pct);
/* one-second meter: call once per loop pass; returns 1 when the values change */
typedef struct { uint32_t t0, shown, emulated, fps, speed; } ui_meter_t;
int ui_meter(ui_meter_t *m, uint32_t now_us, uint32_t shown_total, uint32_t emulated_total, uint32_t native_hz_x100);
/* line `index` (0-based) of a text file such as /Data/PS1/library.txt; 1 if found */
int ui_library_name(const char *path, int index, char *out, unsigned max);
/* "12 MB" style size text */
void ui_size_text(uint32_t bytes, char *out);
