#include "goodboy.h"
#include "../core.h"
#include "video-gl.h"
#include "hb_sdk.h"
#include <string.h>

enum { START_FRAME = 780, END_FRAME = 1140 };
static const uint32_t expected[3][3] = {
    {0x085eddeb, 0x169e8e32, 0x82f07bdc}, // gpSP
    {0x2492418d, 0x1a2dc556, 0x0e997719}, // 44VBA
    {0x7f03775a, 0xbc9d7c75, 0x94940b34}, // gpSP interpreter
};
static struct result { uint32_t frames, elapsed_us, checks[3]; } results[3];
static unsigned core, frame;
static uint32_t start, last_update;
static bool submitted;
arcade_video_t goodboy_video;

static unsigned route(void) {
    unsigned keys = 0;
    if (frame >= START_FRAME) {
        unsigned phase = (frame - START_FRAME) % 160;
        keys = phase < 80 ? LEFT : RIGHT;
        if (phase % 80 < 10) keys |= A;
    } else {
        if ((frame >= 164 && frame < 209) || (frame >= 369 && frame < 780)) keys |= RIGHT;
        if ((frame >= 213 && frame < 237) ||
            (frame >= 261 && frame < 369 && (frame - 261) % 9 < 3) ||
            (frame >= 420 && frame < 780 && (frame - 420) % 60 < 8)) keys |= A;
        if (frame >= 98 && frame < 104) keys |= START;
    }
    return keys;
}
static void present(const uint16_t *pixels, int w, int h, int stride, int x, int ow, int oh, bool wide) {
    int index = frame == 779 ? 0 : frame == 859 ? 1 : frame == 1139 ? 2 : -1;
    if (index >= 0 && w == 240 && h == 160) {
        uint32_t hash = 2166136261u;
        for (int y = 0; y < h; ++y) {
            const uint8_t *row = (const uint8_t *)(pixels + y * stride);
            for (int k = 0; k < w * 2; ++k) hash = (hash ^ row[k]) * 16777619u;
        }
        results[core].checks[index] = hash;
    }
    arcade_gl.game(pixels, w, h, stride, x, ow, oh, wide);
    submitted = true;
}
void goodboy_begin(unsigned selected) {
    core = selected;
    if (core == 1) memset(results, 0, sizeof(results));
    goodboy_video = arcade_gl;
    goodboy_video.benchmark_pad = route;
    goodboy_video.game = present;
    goodboy_video.test_mode = core == 2 ? ARCADE_TEST_INTERPRETER : 0;
    frame = 0;
    submitted = false;
    last_update = hb_time_uptime_us();
}
bool goodboy_after_present(void) {
    uint32_t now = hb_time_uptime_us();
    if (!submitted) return (uint32_t)(now - last_update) > 30000000u;
    submitted = false;
    last_update = now;
    ++frame;
    if (frame == START_FRAME) start = now;
    if (frame != END_FRAME) return false;
    results[core].elapsed_us = now - start;
    results[core].frames = END_FRAME - START_FRAME;
    return true;
}
bool goodboy_passed(unsigned index) {
    return results[index].elapsed_us && !memcmp(results[index].checks, expected[index], sizeof(expected[index]));
}
// Both cores use the same 360-update window. The receipt stores the raw
// microseconds and all three image signatures, so the host can audit it.
static void put_fps(char *digits, uint32_t elapsed) {
    unsigned tenths = 3600000000u / elapsed;
    if (tenths > 999) tenths = 999;
    digits[0] = tenths >= 100 ? '0' + tenths / 100 : ' ';
    digits[1] = '0' + tenths / 10 % 10;
    digits[3] = '0' + tenths % 10;
}
bool goodboy_save(char *summary, unsigned size) {
    static const char path[] = "/Data/Advance/goodboy-fps.bin";
    static const char format[] = "gpSP 00.0  44VBA 00.0 FPS";
    struct result check[3];
    if (!hb_fs_write(path, results, sizeof(results)) || hb_fs_size(path) != sizeof(results) ||
        hb_fs_read(path, check, sizeof(check)) != sizeof(check) || memcmp(results, check, sizeof(check)))
        return false;
    if (size < 32) return false;
    strcpy(summary, format);
    if (goodboy_passed(0)) put_fps(summary+5, results[0].elapsed_us);
    else if (goodboy_passed(2)) {
        memcpy(summary, "Int ", 4);
        put_fps(summary+5, results[2].elapsed_us);
    } else memcpy(summary+5, "----", 4);
    if (goodboy_passed(1)) put_fps(summary+17, results[1].elapsed_us);
    else memcpy(summary+17, "----", 4);
    return true;
}
