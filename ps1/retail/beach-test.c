/* Built only for the physical Crash comparison. The regular Arcade module
   keeps its own library, input, memory cards, and startup behavior. */
#include "psxcommon.h"
#include "libretro.h"
#include "hb_sdk.h"
#include "bridge.h"
#include "../../crash/beach-meter.h"
#include <stdio.h>
#define TEST_DIR "/Data/Crash/"
enum { PAGE = 65536, STATE_SIZE = 0x440000, MAX_KEYS = 512 };
static uint8_t pad[MAX_KEYS];
static unsigned loaded, offset, steps, pad_length;
static bool io_failed, finished;
static bool result_saved;
static char result_title[40];
static struct beach_meter meter;
extern char CdromId[];
extern void nano_audio_enable(bool);
extern const void *nano_native_table;

static void *open_state(const char *unused, const char *mode) {
    (void)unused;
    offset = 0;
    loaded = ~0u;
    /* The display buffer is idle while the saved beach scene is restored.
       Reuse its first 64 KiB so the module fits the loader's 4 MiB budget. */
    return mode[0] == 'r' ? retail_pixels() : NULL;
}
static int read_state(void *file, void *dst, uint32_t count) {
    uint8_t *page = file;
    if (count > STATE_SIZE - offset) { io_failed = true; return -1; }
    uint8_t *p = dst;
    unsigned left = count;
    while (left) {
        if (loaded != offset / PAGE) {
            char path[48];
            sprintf(path, TEST_DIR "pcsx-state/%02x", offset / PAGE);
            if (hb_fs_read(path, page, PAGE) != PAGE) { io_failed = true; return -1; }
            loaded = offset / PAGE;
        }
        unsigned within = offset % PAGE, n = PAGE - within;
        if (n > left) n = left;
        memcpy(p, page + within, n);
        p += n; offset += n; left -= n;
    }
    return (int)count;
}
static long seek_state(void *file, long value, int whence) {
    (void)file;
    int64_t pos = (whence == SEEK_CUR ? (int64_t)offset : 0) + value;
    if ((whence != SEEK_CUR && whence != SEEK_SET) || pos < 0 || pos > STATE_SIZE) {
        io_failed = true;
        return -1;
    }
    return offset = (unsigned)pos;
}
static void close_state(void *file) { (void)file; }
static bool record(const char *stage, int z) {
    static char s[350], readback[sizeof(s)];
    int n = sprintf(s, "stage=%s\ndisc=%.9s\nstep=%u\nz=%d\nstart_z=%d\nend_z=%d\n"
        "beach_us=%u\nupdates=%u\nchanged_pictures=%u\noptimized_blocks_loaded=%u\n",
        stage, CdromId, steps, z, meter.start_z, meter.end_z, meter.elapsed_us,
        meter.updates, meter.pictures, (unsigned)(nano_native_table != NULL));
    if (n <= 0 || n >= (int)sizeof(s)) return false;
    const char *path = TEST_DIR "pcsx-run.txt";
    return hb_fs_write(path, s, n) && hb_fs_size(path) == (unsigned)n &&
           hb_fs_read(path, readback, n) == (unsigned)n && !memcmp(s, readback, n);
}
static int crash_z(void) {
    int z;
    memcpy(&z, (uint8_t *)retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM) + 0x9e0b4 + 128 + 8, sizeof(z));
    return z;
}
bool beach_restore(void) {
    if (strcmp(CdromId, "SCES00344")) { record("wrong-disc", 0); return false; }
    pad_length = hb_fs_size(TEST_DIR "pcsx.pad");
    if (!pad_length || pad_length > MAX_KEYS || hb_fs_read(TEST_DIR "pcsx.pad", pad, pad_length) != pad_length) {
        record("missing-input", 0); return false;
    }
    struct PcsxSaveFuncs original = SaveFuncs;
    SaveFuncs.open = open_state;
    SaveFuncs.read = read_state;
    SaveFuncs.seek = seek_state;
    SaveFuncs.close = close_state;
    bool restored = retro_unserialize("beach", STATE_SIZE);
    SaveFuncs = original;
    memset(retail_pixels(), 0, PAGE);
    if (!restored || io_failed || crash_z() != 34188544) { record("restore-failed", 0); return false; }
    nano_audio_enable(false);
    record("beach-spawn", crash_z());
    return true;
}
unsigned beach_pad(void) { return steps < pad_length ? pad[steps] : 0; }
bool beach_finished(void) { return finished; }
const char *beach_result_title(void) { return result_title; }
const char *beach_result_status(void) { return result_saved ? "Result saved" : "Could not save result"; }
void beach_present(bool changed) {
    int z = crash_z();
    ++steps;
    beach_sample(&meter, z, changed, hb_time_uptime_us());
    if (meter.done || steps >= pad_length) {
        bool passed = meter.done && meter.pictures && meter.elapsed_us;
        if (passed) {
            unsigned hundredths = ((uint64_t)meter.pictures * 100000000 + meter.elapsed_us / 2) / meter.elapsed_us;
            sprintf(result_title, "Beach: %u.%02u FPS", hundredths / 100, hundredths % 100);
        } else {
            strcpy(result_title, "Beach route incomplete");
        }
        result_saved = record(passed ? "pass" : "route-incomplete", z);
        finished = true;
    }
}
