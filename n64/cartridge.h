#pragma once
#include <stdbool.h>
#include "hb_surface_input.h"
bool n64_picker_open(void);
bool n64_picker_touch(const hb_spoint_t *touch);
const char *n64_cart_name(void);
void n64_cart_close(void);
