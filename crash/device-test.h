#pragma once
#include "beach-meter.h"
#include "hb_heap.h"
#include "hb_sdk.h"
extern unsigned c1_ticks, peak_heap, crash_error;
extern int observation[12];
extern int sprintf(char *, const char *, ...);
#define TEST_DIR "/Data/Crash/"
static uint8_t route[4096];
static unsigned route_length, levels_seen, boxes_missed, jungle_ticks;
static int prior_level = -1, jungle_idle_z;
static bool replay, jungle_moved;
static struct beach_meter beach;
static void test_report(const char *stage) {
    char text[480];
    int length = sprintf(text,
        "stage=%s\ntick=%u\nlevel=%d\nlevels_seen=%u\nboxes_missed=%u\njungle_idle_z=%d\njungle_z=%d\n"
        "jungle_moved=%u\nstart_z=%d\nend_z=%d\nbeach_us=%u\nupdates=%u\nchanged_pictures=%u\n"
        "engine_peak=%u\nerror=%u\nfree_bytes=%u\nlargest_block=%u\n",
        stage, c1_ticks, observation[0], levels_seen, boxes_missed, jungle_idle_z, observation[4],
        (unsigned)jungle_moved, beach.start_z, beach.end_z, beach.elapsed_us, beach.updates, beach.pictures,
        peak_heap, crash_error, hb_os_heap_free(), hb_os_heap_largest());
    if (length > 0 && length < (int)sizeof(text))
        hb_fs_write(TEST_DIR "native-run.txt", text, length);
}
static void test_init(void) {
    route_length = hb_fs_size(TEST_DIR "native.pad");
    if (route_length && route_length <= sizeof(route) && !hb_fs_exists(TEST_DIR "native-pass.txt") &&
        hb_fs_read(TEST_DIR "native.pad", route, route_length) == route_length) {
        replay = true;
        test_report("launch");
    }
}
static unsigned test_pad(void) {
    unsigned m = route[c1_ticks];
    return ((m & 1) ? 0x1000 : 0) | ((m & 2) ? 0x4000 : 0) | ((m & 4) ? 0x8000 : 0) |
           ((m & 8) ? 0x2000 : 0) | ((m & 16) ? 128 : 0) | ((m & 32) ? 64 : 0);
}
static void test_frame(bool changed) {
    static const int expected[] = {25, 9, 45, 25, 12};
    int lid = observation[0];
    if (lid != prior_level) {
        prior_level = lid;
        if (levels_seen < 5 && lid == expected[levels_seen]) ++levels_seen;
        else levels_seen = 6;
        test_report("entered-level");
    }
    if (lid == 9 && observation[1]) {
        bool was_done = beach.done;
        beach_sample(&beach, observation[4], changed, hb_time_uptime_us());
        if (!was_done && beach.done) test_report("beach-timed");
    }
    if (lid == 45 && observation[6] > (int)(boxes_missed * 256))
        boxes_missed = (unsigned)observation[6] / 256;
    if (lid == 12) {
        if (jungle_ticks == 108) jungle_idle_z = observation[4];
        if (jungle_ticks == 145 && observation[1] && jungle_idle_z - observation[4] > 65536)
            jungle_moved = true;
        ++jungle_ticks;
    }
    if (c1_ticks >= route_length) {
        bool pass = levels_seen == 5 && boxes_missed == 38 && beach.done && beach.pictures && jungle_moved;
        test_report(pass ? "pass" : "route-incomplete");
        if (pass) hb_fs_write(TEST_DIR "native-pass.txt", "PASS\n", 5);
        replay = false;
    }
}
