#pragma once
#include "hb_raw_surface.h"
#include "hb_shared.h"
#include <stdbool.h>
#include "video.h"

/* The bundled core uses the launcher's surface and touch sample. A false
   frame result returns from the game library to the system picker. */
typedef bool (*arcade_frame_t)(const hb_spoint_t *touch);
typedef arcade_frame_t (*arcade_entry_t)(void *fb, int w, int h, hb_shared_t *shared, const arcade_video_t *video);
