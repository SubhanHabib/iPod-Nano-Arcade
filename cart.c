#include "core.h"
#include "library.h"
#include "video.h"
#include "battery.h"
#include "hb_heap.h"
#include "hb_sdk.h"
#include <string.h>

const char *load_cart(const char *path, const uint8_t *fallback, size_t fallback_size, size_t min, size_t max,
                      uint8_t **out, size_t *length, size_t *capacity) {
    if (HB_APP_AUX_BLOCK) {
        hb_os_free(HB_APP_AUX_BLOCK);
        HB_APP_AUX_BLOCK = NULL;
    }
    const char *selected = nano_library_cart(path);
    if (selected != path && !hb_fs_exists(selected)) return "Missing library cartridge";
    path = selected;
#ifdef NANO_ADVANCE
    if (nano_video && nano_video->benchmark_pad) {
        path = "/Data/Advance/Game.gba";
        if (!hb_fs_exists(path)) return "Goodboy test ROM missing";
    }
#endif
    bool external = hb_fs_exists(path);
    *length = external ? hb_fs_size(path) : fallback_size;
    if (*length < min || *length > max)
        return "Cartridge size unsupported";
    for (*capacity = 1; *capacity < *length; *capacity *= 2) {
    }
    // VBA can fetch a word that straddles the end of a mirrored cartridge.
#ifdef NANO_POCKET
    size_t allocation = *length; // Pocket bounds-checks each byte before reading.
#elif defined(NANO_GBA_COMPACT_CART)
    // Unused mirrored addresses read as padding through advance_rom_at().
    size_t allocation = *length + 4;
#else
    size_t allocation = *capacity + 4;
#endif
    if (hb_os_heap_largest() < allocation || !(*out = hb_os_alloc(allocation)))
        return "Cartridge exceeds free RAM";
    HB_APP_AUX_BLOCK = *out;
    if (external) {
        if (hb_fs_read_chunked(path, *out, *length) != *length)
            return "Cartridge read failed";
    } else
        memcpy(*out, fallback, *length);
    memset(*out + *length, 0xff, allocation - *length);
    nano_battery_identify(*out, *length);
    return NULL;
}

static uint32_t scratch[(0x22000 + 8) / sizeof(uint32_t)];
void battery_open(void) {
    size_t size = 0;
    uint8_t *data = core_battery(&size);
    nano_battery_open(data, size, scratch, sizeof(scratch));
}
bool battery_write(void) { return nano_battery_write(); }
