#pragma once
#include "hb_raw_surface.h"
#include <stdbool.h>
bool nano_library_open(const char *system);
bool nano_library_waiting(void);
void nano_library_enable_back(void);
bool nano_library_back_requested(void);
bool nano_library_touch(const hb_spoint_t *touch);
const char *nano_library_cart(const char *fallback);
const char *nano_library_disc(const char *file);
