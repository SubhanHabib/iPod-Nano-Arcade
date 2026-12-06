#include <stdint.h>
// The mixer requests one fixed-rate buffer per output channel. Keep those
// three buffers in the app arena so relaunching releases all mixer state.
#include "compat.h"
static uint32_t channels[3][6144];
static unsigned allocated;
static void *resize_channel(void *p, size_t n) {
    if (n > sizeof(channels[0]))
        return nullptr;
    if (p)
        return p;
    return allocated < 3 ? channels[allocated++] : nullptr;
}
static void release_channel(void *) {}
#define realloc resize_channel
#define free release_channel
#include "sound.cpp"
