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

static void cart_close(void);
static int release_cache(void) {
    cart_close();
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


/* Environment check (/Data/Advance/bench.txt): CPU loop speed, cached-memory
   read speed for static, heap and stack buffers, and cartridge read speed.
   Each result line is written before the next test, so a crash leaves the
   lines that finished. Results go to /Data/Advance/bench-result.txt. */
static char bench_text[1024];
static unsigned bench_len;
static void bench_line(const char *name, uint32_t a, uint32_t b) {
    uint32_t v[2] = {a, b};
    while (*name && bench_len < sizeof(bench_text) - 32) bench_text[bench_len++] = *name++;
    for (int i = 0; i < 2; ++i) {
        char d[10]; int n = 0; uint32_t x = v[i];
        bench_text[bench_len++] = ' ';
        do { d[n++] = (char)('0' + x % 10); x /= 10; } while (x);
        while (n) bench_text[bench_len++] = d[--n];
    }
    bench_text[bench_len++] = '\n';
    hb_fs_write("/Data/Advance/bench-result.txt", bench_text, bench_len);
}
static volatile uint32_t bench_sink;
/* Reads `bytes` of buf `passes` times; returns microseconds. */
static uint32_t bench_read(const uint32_t *buf, uint32_t bytes, uint32_t passes) {
    uint32_t sum = 0, start = (uint32_t)hb_time_uptime_us();
    for (uint32_t p = 0; p < passes; ++p)
        for (uint32_t i = 0; i < bytes / 4; i += 4) sum += buf[i] + buf[i + 1] + buf[i + 2] + buf[i + 3];
    bench_sink = sum;
    return (uint32_t)hb_time_uptime_us() - start;
}
static uint32_t bench_write(uint32_t *buf, uint32_t bytes, uint32_t passes) {
    uint32_t start = (uint32_t)hb_time_uptime_us();
    for (uint32_t p = 0; p < passes; ++p)
        for (uint32_t i = 0; i < bytes / 4; ++i) buf[i] = i + p;
    return (uint32_t)hb_time_uptime_us() - start;
}
/* MB/s from 16 MiB of traffic. */
#define BENCH_MBS(us) ((uint32_t)(16u * 1000000u / ((us) ? (us) : 1)))
static void gpsp_bench(const char *cart) {
    bench_len = 0;
    bench_line("# test value_a value_b (us, then MB/s or loops per us x1000)", 0, 0);
    uint32_t n = 20000000u, start = (uint32_t)hb_time_uptime_us();
    __asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc");
    uint32_t us = (uint32_t)hb_time_uptime_us() - start;
    bench_line("alu_20M_loops_us loops_per_us_x1000", us, (uint32_t)(20000000ull * 1000u / (us ? us : 1)));
    uint32_t *st = (uint32_t *)transfer;
    us = bench_read(st, 4096, 4096); bench_line("static_4k_read us MBps", us, BENCH_MBS(us));
    us = bench_read(st, 32768, 512); bench_line("static_32k_read us MBps", us, BENCH_MBS(us));
    us = bench_write(st, 32768, 512); bench_line("static_32k_write us MBps", us, BENCH_MBS(us));
    uint32_t stack[1024];
    for (int i = 0; i < 1024; ++i) stack[i] = (uint32_t)i;
    us = bench_read(stack, 4096, 4096); bench_line("stack_4k_read us MBps", us, BENCH_MBS(us));
    uint32_t *heap = hb_os_alloc(256 * 1024);
    if (heap) {
        us = bench_read(heap, 4096, 4096); bench_line("heap_4k_read us MBps", us, BENCH_MBS(us));
        us = bench_read(heap, 256 * 1024, 64); bench_line("heap_256k_read us MBps", us, BENCH_MBS(us));
        us = bench_write(heap, 256 * 1024, 64); bench_line("heap_256k_write us MBps", us, BENCH_MBS(us));
        start = (uint32_t)hb_time_uptime_us();
        for (int i = 0; i < 16; ++i) memcpy(heap, heap + 32768, 128 * 1024);
        us = (uint32_t)hb_time_uptime_us() - start;
        bench_line("heap_memcpy_2MiB us MBps", us, (uint32_t)(2000000u / (us ? us : 1)));
        hb_os_free(heap);
    } else {
        bench_line("heap_256k_alloc_failed largest", hb_os_heap_largest(), hb_os_heap_free());
    }
    if (cart && hb_fs_size(cart) >= (1u << 20) && nano_disc_open(cart)) {
        start = (uint32_t)hb_time_uptime_us();
        uint32_t got = 0;
        while (got < (1u << 20)) { uint32_t k = nano_disc_read(transfer, sizeof(transfer)); if (!k) break; got += k; }
        nano_disc_close();
        us = (uint32_t)hb_time_uptime_us() - start;
        bench_line("cart_read_1MiB us KBps", us, (uint32_t)((uint64_t)got * 1000000u / 1024u / (us ? us : 1)));
        start = (uint32_t)hb_time_uptime_us();
        nano_disc_open(cart); nano_disc_close();
        bench_line("cart_open_close us", (uint32_t)hb_time_uptime_us() - start, 0);
    }
    bench_line("heap_largest heap_free", hb_os_heap_largest(), hb_os_heap_free());
    bench_line("done", 0, 0);
}
const char *gpsp_cart_open(size_t *size) {
    cart_close();
    const char *fallback = "/Data/Advance/Game.gba";
    path = nano_library_cart(fallback);
    if (gpsp_testing()) path = fallback;
    if (hb_fs_exists("/Data/Advance/bench.txt")) gpsp_bench(path);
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
/* The cart file stays open between page misses (open+close costs ~14 ms on
   the Nano). The SDK cannot seek, so a read behind the current position
   reopens the file; a read ahead skips forward. */
bool gpsp_cart_keep = true;
static bool cart_is_open;
static size_t cart_pos;
static void cart_close(void) {
    if (cart_is_open) nano_disc_close();
    cart_is_open = false;
}
static bool cart_read_body(size_t offset, void *dest, size_t length) {
    if (rom) { memcpy(dest, rom + offset, length); return true; }
    if (cart_is_open && offset < cart_pos) cart_close();
    if (!cart_is_open) {
        if (!nano_disc_open(path)) return false;
        cart_is_open = true;
        cart_pos = 0;
    }
    bool ok = true;
    while (cart_pos < offset && ok) {
        size_t skip = offset - cart_pos < sizeof(transfer) ? offset - cart_pos : sizeof(transfer);
        ok = read_exact(transfer, skip);
        cart_pos += skip;
    }
    if (ok) ok = read_exact(dest, length);
    cart_pos += length;
    if (!ok || !gpsp_cart_keep) cart_close();
    return ok;
}
