#pragma once
#include "../video.h"

extern arcade_video_t goodboy_video;
void goodboy_begin(unsigned core);
bool goodboy_after_present(void);
bool goodboy_passed(unsigned index);
bool goodboy_save(char *summary, unsigned size);
