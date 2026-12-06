#include "../core.h"
#include "../battery.h"
#include "../library.h"
#include "../video.h"
#include "hb_heap.h"
#include "hb_sdk.h"
#include <string.h>

extern const uint8_t demo[], demo_end[];
extern bool nano_disc_open(const char *path);
extern uint32_t nano_disc_read(void *dest, uint32_t length);
extern void nano_disc_close(void);

static uint8_t *rom;
static const char *path;
static uint8_t transfer[32768];
static void *page_cache;

static int release_cache(void) {
    if (page_cache) hb_os_free(page_cache);
    page_cache = NULL;
    return 1;
}
bool gpsp_testing(void) { return nano_video && nano_video->benchmark_pad && nano_video->test_mode != ARCADE_TEST_LIBRARY; }
bool gpsp_test_interpreter(void) { return gpsp_testing() && nano_video->test_mode == ARCADE_TEST_INTERPRETER; }
void gpsp_snapshot(const uint32_t *data, unsigned size, bool interpreter) {
    hb_fs_write(interpreter ? "/Data/Advance/gpsp-int-diag.bin" : "/Data/Advance/gpsp-jit-diag.bin", data, size);
}
void *nano_gpsp_alloc(size_t bytes) {
    if (page_cache || bytes != (1u << 20)) return NULL;
    page_cache = hb_os_alloc(bytes);
    if (page_cache) hb_shared->prepare_unload = release_cache;
    return page_cache;
}
void nano_gpsp_free(void *p) {
    if (p == page_cache) release_cache();
}

static bool read_exact(void *dest, size_t length) {
    uint8_t *p = dest;
    while (length) {
        size_t n = length < sizeof(transfer) ? length : sizeof(transfer);
        if (nano_disc_read(p, n) != n) return false;
        p += n;
        length -= n;
    }
    return true;
}

const char *gpsp_cart_open(size_t *size) {
    const char *fallback = "/Data/Advance/Game.gba";
    path = nano_library_cart(fallback);
    if (gpsp_testing()) path = fallback;
    bool external = hb_fs_size(path) != 0;
    if (!external && path != fallback) return "Missing library cartridge";
    *size = external ? hb_fs_size(path) : (size_t)(demo_end - demo);
    if (*size < 192 || *size > (32u << 20)) return "Cartridge size unsupported";
    if (!external) {
        rom = (uint8_t *)demo;
    } else if (*size <= hb_os_heap_largest() && (rom = hb_os_alloc(*size))) {
        HB_APP_AUX_BLOCK = rom;
        if (hb_fs_read_chunked(path, rom, *size) != *size) return "Cartridge read failed";
    }
    if (rom) {
        if (rom[0xb2] != 0x96) return "Invalid GBA cartridge";
        nano_battery_identify(rom, *size);
        return NULL;
    }
    // A large .gba can exceed the largest OS allocation. Walk it once for
    // its original save key, then service gpSP ROM-cache misses from disk.
    if (!nano_disc_open(path)) return "Cartridge open failed";
    uint32_t hash = 2166136261u;
    for (size_t pos = 0; pos < *size;) {
        size_t n = *size - pos;
        if (n > sizeof(transfer)) n = sizeof(transfer);
        if (!read_exact(transfer, n) || (!pos && transfer[0xb2] != 0x96)) {
            nano_disc_close();
            return "Invalid or unreadable cartridge";
        }
        for (size_t i = 0; i < n; ++i) hash = (hash ^ transfer[i]) * 16777619u;
        pos += n;
    }
    nano_disc_close();
    nano_battery_key(hash);
    return NULL;
}

static bool cart_read_body(size_t offset, void *dest, size_t length);
/* Cart reads (gpSP ROM page swaps) count as disc time in frame-timing.txt. */
bool gpsp_cart_read(size_t offset, void *dest, size_t length) {
    uint32_t start = hb_time_uptime_us();
    bool ok = cart_read_body(offset, dest, length);
    if (nano_video && nano_video->add_time) nano_video->add_time(ARCADE_TIME_DISC, hb_time_uptime_us() - start);
    return ok;
}
static bool cart_read_body(size_t offset, void *dest, size_t length) {
    if (rom) { memcpy(dest, rom + offset, length); return true; }
    if (!nano_disc_open(path)) return false;
    bool ok = true;
    while (offset && ok) {
        size_t skip = offset < sizeof(transfer) ? offset : sizeof(transfer);
        ok = read_exact(transfer, skip);
        offset -= skip;
    }
    if (ok) ok = read_exact(dest, length);
    nano_disc_close();
    return ok;
}
