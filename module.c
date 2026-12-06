#include "module.h"
#include "library.h"

const arcade_video_t *nano_video;

extern void *payload_entry(int, void *, int, int, hb_shared_t *);

static bool module_frame(const hb_spoint_t *touch) {
    hb_raw_frame(touch);
    return !nano_library_back_requested();
}

arcade_frame_t nano_arcade_entry(void *fb, int w, int h, hb_shared_t *shared, const arcade_video_t *video) {
    if (!payload_entry(0, fb, w, h, shared)) return 0;
    nano_video=video;
    if (video) hb_raw_init(w,h);
    nano_library_enable_back();
    return module_frame;
}
