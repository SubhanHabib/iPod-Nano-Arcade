#pragma once
#include "../video.h"
extern const arcade_video_t arcade_gl;
void arcade_gl_frame(int width, int height);
void arcade_gl_present(void);
/* Records one launcher frame: start, end of the core, end of drawing (us). */
void arcade_gl_timing(uint32_t start, uint32_t core_end, uint32_t end, bool game_running);
void arcade_gl_menu(void);
void arcade_gl_select(const char *log_path, bool use_rgba_tiles, const char *core_name);
void arcade_gl_controls(void);

void arcade_gl_show_fps(bool enabled);
