#pragma once
#include "../video.h"
extern const arcade_video_t arcade_gl;
void arcade_gl_frame(int width, int height);
void arcade_gl_present(void);
void arcade_gl_menu(void);
void arcade_gl_select(const char *log_path, bool use_rgba_tiles);
void arcade_gl_controls(void);

void arcade_gl_show_fps(bool enabled);
