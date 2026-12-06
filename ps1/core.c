#include "../core.h"
#include "../library.h"
#include "../battery.h"
#include "hb_heap.h"
#include "hb_sdk.h"
#include "retail/bridge.h"
#include "retail/disc-format.h"
#include "cpu.h"
#include "dev/gpu.h"
#include "log.h"
#include "../video.h"
#include "retail/nano-gl.h"
#include <string.h>
const unsigned screen_width = 320, screen_height = 240, stride = 320;
const bool shoulders = true;
bool ps1_demo;
extern const uint8_t demo[], demo_end[];
static psx_cpu_t cpu __attribute__((aligned(8)));
static psx_gpu_t gpu;
static uint8_t *ram;
static uint8_t scratchpad[1024];
static unsigned irq;
static bool failed, waiting;
// The bundled PSXE demo never reads the blank image when display is disabled.
void *psx_gpu_alloc(size_t n) { return n == PSX_GPU_VRAM_SIZE ? demo_vram() : NULL; }

// This path also runs before the C library has an arena.
static char memory_message[] = "PS1 low RAM: 00000 KiB block";
static const char *memory_error(uint32_t bytes) {
    uint32_t kib = bytes / 1024;
    for (unsigned i = sizeof("PS1 low RAM: 00000") - 1; i > sizeof("PS1 low RAM: ") - 1; --i) {
        memory_message[i - 1] = '0' + kib % 10;
        kib /= 10;
    }
    if (!ps1_demo)
        hb_fs_write(DISC_DIRECTORY "/memory-error.txt", memory_message, sizeof(memory_message) - 1);
    return memory_message;
}
static void write_record(const char *path, const char *const *fields, uint32_t *values, unsigned count) {
    char report[768];
    unsigned n = 0;
    for (unsigned i = 0; i < count; i++) {
        for (const char *p = fields[i]; *p; p++) report[n++] = *p;
        if (i) {
            unsigned first = n;
            do { report[n++] = '0' + values[i] % 10; values[i] /= 10; } while (values[i]);
            for (unsigned last = n - 1; first < last; ++first, --last) {
                char c = report[first]; report[first] = report[last]; report[last] = c;
            }
        }
    }
    report[n++] = '\n';
    hb_fs_write(path, report, n);
}
static uint32_t heap_free_at_start, heap_largest_at_start, heap_free_before_console, heap_largest_before_console;
static void write_memory_record(const char *status, uint32_t request, uint32_t largest, uint32_t total) {
    const char *fields[] = {status, "\nrequest_bytes=", "\nlargest_bytes=", "\nfree_bytes=",
                            "\nheap_free_at_core_start=", "\nheap_largest_at_core_start=",
                            "\nheap_free_before_console_ram=", "\nheap_largest_before_console_ram=",
                            "\nconsole_ram_bytes=", "\nemulator_heap_blocks=", "\nemulator_heap_bytes=",
                            "\nemulator_heap_peak_bytes=", "\nemulator_heap_largest_request=",
                            "\nsmall_pool_used_bytes=", "\nsmall_pool_bytes=", "\nnative_pack_heap_bytes=",
                            "\npal_pages_heap_bytes=", "\ngl_triangles_mode="};
    uint32_t values[] = {0, request, largest, total, heap_free_at_start, heap_largest_at_start,
                         heap_free_before_console, heap_largest_before_console, HB_APP_AUX_BLOCK ? 2u << 20 : 0,
                         retail_heap_blocks(), retail_heap_bytes(), retail_heap_peak(), retail_heap_largest_request(),
                         retail_small_used(), retail_small_size(), retail_native_bytes(),
                         retail_pages_bytes(), (uint32_t)nano_gl_mode};
    write_record(DISC_DIRECTORY "/memory.txt", fields, values, sizeof(values) / sizeof(values[0]));
}
/* GL test timing: one line per 10 s window, appended to timing.txt. */
static char timing_log[2048];
static unsigned timing_len, timing_windows;
static uint32_t busy_us, window_busy_us, window_video_start;
static void timing_text(const char *t) {
    while (*t && timing_len < sizeof(timing_log) - 1) timing_log[timing_len++] = *t++;
}
static void timing_number(uint32_t v) {
    char digits[10];
    unsigned n = 0;
    do { digits[n++] = '0' + v % 10; v /= 10; } while (v);
    while (n && timing_len < sizeof(timing_log) - 1) timing_log[timing_len++] = digits[--n];
}
static void save_timing(uint32_t elapsed_us, uint32_t shown, uint32_t emulated, uint32_t busy) {
    if (timing_len > sizeof(timing_log) - 200) return;
    if (!timing_windows++) timing_text("mode window elapsed_ms shown_frames shown_fps_x10 ps1_frames ps1_fps_x10 core_us_per_ps1_frame core_busy_pct\n");
    timing_text(nano_gl_mode ? "gl " : "software ");
    timing_number(timing_windows); timing_text(" ");
    timing_number(elapsed_us / 1000); timing_text(" ");
    timing_number(shown); timing_text(" ");
    timing_number((uint32_t)((uint64_t)shown * 10000000u / elapsed_us)); timing_text(" ");
    timing_number(emulated); timing_text(" ");
    timing_number((uint32_t)((uint64_t)emulated * 10000000u / elapsed_us)); timing_text(" ");
    timing_number(emulated ? busy / emulated : 0); timing_text(" ");
    timing_number((uint32_t)((uint64_t)busy * 100u / elapsed_us)); timing_text("\n");
    hb_fs_write(DISC_DIRECTORY "/timing.txt", timing_log, timing_len);
}
/* GL mode fails safe: gl-error.txt says why it fell back to software. A
   "starting" marker is written before a GL run and cleared after 10 s of
   play, so a run that took the OS down disables GL on the next launch. */
extern uint32_t hb_fs_read_chunked(const char *, void *, uint32_t);
extern uint32_t hb_fs_size(const char *);
#define GL_ERROR DISC_DIRECTORY "/gl-error.txt"
static void gl_error(const char *why, uint32_t a, uint32_t b) {
    const char *fields[] = {why, "\nlargest_bytes=", "\nfree_bytes=", "\n"};
    write_record(GL_ERROR, fields, (uint32_t[]){0, a, b, 0}, 3);
}
static bool gl_requested(void) {
    if (!nano_video || !nano_video->primitives || !hb_fs_exists(DISC_DIRECTORY "/gl-triangles.txt")) return false;
    char mark[8] = {0};
    if (hb_fs_size(GL_ERROR) >= 8 && hb_fs_read_chunked(GL_ERROR, mark, 8) == 8 && !memcmp(mark, "starting", 8)) {
        gl_error("software: the last GL run stopped before 10 s of play (crash?). Delete gl-error.txt to try GL again.",
                 hb_os_heap_largest(), hb_os_heap_free());
        return false;
    }
    if (hb_fs_size(GL_ERROR) >= 9) {
        char head[9] = {0};
        if (hb_fs_read_chunked(GL_ERROR, head, 9) == 9 && !memcmp(head, "software:", 9)) return false;
    }
    return true;
}
/* The driver copies each upload into the app heap: a 16-bit 256 x 256 page
   needs 128 KB plus slack in one block. */
static bool gl_memory_ok(void) {
    uint32_t largest = hb_os_heap_largest(), total = hb_os_heap_free();
    if (largest < 192 * 1024 || total < 384 * 1024) {
        gl_error("skipped: too little heap for GL textures", largest, total);
        return false;
    }
    gl_error("starting", largest, total);
    return true;
}
static void gl_survived(void) {
    gl_error("ok: GL ran 10 s", hb_os_heap_largest(), hb_os_heap_free());
}
extern uint8_t retail_stack[], retail_stack_top[];
static unsigned callbacks, drawn, surface_redraws;
static bool recorded_picture;
static bool card_active, card_dirty;
static uint32_t last_card_save, play_started_ms;
static uint32_t window_start, window_frames, last_video, sample_ms, sample_frames;
static void save_fps(void) {
    if (!sample_ms) return;
    uint32_t hundredths = (sample_frames * 100000u + sample_ms / 2) / sample_ms;
    const char *fields[] = {"Game pictures sent to the screen", "\nframes=", "\nelapsed_ms=", "\nFPS=", ".", ""};
    uint32_t values[] = {0, sample_frames, sample_ms, hundredths / 100, hundredths / 10 % 10, hundredths % 10};
    write_record(nano_library_disc("fps.txt"), fields, values, 6);
}
extern uint8_t nano_card_record[];
void nano_card_changed(void) {
    if (card_active) card_dirty = true;
}
void retail_close_card(void) {
    if (card_dirty && nano_battery_write()) card_dirty = false;
    if (recorded_picture) save_fps();
    card_active = false;
}
static void startup_progress(const char *stage) {
#ifdef NANO_BEACH_TEST
    (void)stage;
    return;
#endif
    uint8_t *used = retail_stack;
    while (used < retail_stack_top && *used == 0xa5) ++used;
    const char *fields[] = {stage, "\ncallbacks=", "\nframes_drawn=", "\nstack_peak_bytes=", "\nelapsed_ms=", "\ncore_video_frames=", "\nsurface_redraws="};
    write_record(DISC_DIRECTORY "/progress.txt", fields,
                 (uint32_t[]){0, callbacks, drawn, (uint32_t)(retail_stack_top - used),
                              hb_time_uptime_ms() - play_started_ms, retail_video_frames(), surface_redraws}, 7);
}
void retail_frame_complete(bool redrawn) {
#ifdef NANO_BEACH_TEST
    bool changed = beach_video_changed();
    beach_present(redrawn && changed);
    return;
#endif
    ++drawn;
    if (redrawn) ++surface_redraws;
    uint32_t now = hb_time_uptime_us();
    if (card_dirty && now - last_card_save >= 1000000u) {
        if (nano_battery_write()) card_dirty = false;
        last_card_save = now;
    }
    if (!recorded_picture && retail_has_picture()) {
        recorded_picture = true;
        window_start = now;
        last_video = retail_video_frames();
        window_video_start = last_video;
        window_busy_us = busy_us;
        startup_progress("first game picture drawn");
        write_memory_record("first game picture", 0, hb_os_heap_largest(), hb_os_heap_free());
    } else if ((drawn & (drawn - 1)) == 0 || (drawn % 2048) == 0) {
        startup_progress(recorded_picture ? "game picture drawn" : "waiting for game video");
    }
    if (recorded_picture) {
        uint32_t video = retail_video_frames();
        if (redrawn && video != last_video) ++window_frames;
        last_video = video;
        uint32_t elapsed = now - window_start;
        if (elapsed >= 10000000u) {
            bool first = !sample_ms;
            sample_ms = elapsed / 1000u;
            sample_frames = window_frames;
            save_timing(elapsed, window_frames, video - window_video_start, busy_us - window_busy_us);
            window_video_start = video;
            window_busy_us = busy_us;
            window_start = now;
            window_frames = 0;
            if (first) save_fps();
            if (first && nano_gl_mode) gl_survived();
        }
    }
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
const char *core_start(void) {
    ps1_demo = !hb_fs_exists(nano_library_disc("disc.idx"));
    if (ps1_demo && nano_library_cart(NULL)) return "Missing library disc";
    if (!ps1_demo) {
        if (!retail_media_ready())
            return "Invalid PS1 disc index";
        heap_free_at_start = hb_os_heap_free();
        heap_largest_at_start = hb_os_heap_largest();
        nano_gl_mode = gl_requested();
        if (HB_APP_AUX_BLOCK) {
            hb_os_free(HB_APP_AUX_BLOCK);
            HB_APP_AUX_BLOCK = NULL;
        }
        uint32_t largest = hb_os_heap_largest();
        heap_free_before_console = hb_os_heap_free();
        heap_largest_before_console = largest;
        const size_t console_ram = 2 * 1024 * 1024;
        if (largest < console_ram || !(HB_APP_AUX_BLOCK = hb_os_alloc(console_ram))) {
            write_memory_record("console allocation failed", console_ram, largest, hb_os_heap_free());
            return memory_error(largest);
        }
        memset(HB_APP_AUX_BLOCK, 0, console_ram);
        if (nano_gl_mode) nano_gl_mode = gl_memory_ok();
        memset(retail_stack, 0xa5, (uintptr_t)retail_stack_top - (uintptr_t)retail_stack);
        if (retail_start_on_stack(DISC_DIRECTORY "/Game.bin")) {
            uint8_t *card = retail_card_data();
#ifdef NANO_BEACH_TEST
            card = NULL;
#endif
            if (card) {
                nano_battery_open(card, 128 * 1024, nano_card_record, 128 * 1024 + 8);
                card_active = true;
            }
            play_started_ms = hb_time_uptime_ms();
            last_card_save = hb_time_uptime_us();
            write_memory_record("disc booted", 0, hb_os_heap_largest(), hb_os_heap_free());
            startup_progress("disc booted");
            return NULL;
        }
        uint32_t remaining = retail_failure_largest();
        write_memory_record("core boot failed", retail_failed_request(), remaining, retail_failure_free());
        hb_os_free(HB_APP_AUX_BLOCK);
        HB_APP_AUX_BLOCK = NULL;
        return retail_failed_request() ? memory_error(remaining) : "Disc boot failed";
    }
    const size_t total = 0x200000;
    if (demo_end - demo < 2048 || memcmp(demo, "PS-X EXE", 8))
        return "Invalid PS-X EXE";
    uint32_t entry = le32(demo + 0x10), addr = le32(demo + 0x18) & 0x1fffffffu, size = le32(demo + 0x1c);
    if (addr > 0x200000 || size > 0x200000 - addr || size > (size_t)(demo_end - demo - 2048) || (entry & 3) ||
        (entry & 0x1fffffff) < addr || (entry & 0x1fffffff) - addr >= size)
        return "Invalid PS-X address";
    if (HB_APP_AUX_BLOCK) {
        hb_os_free(HB_APP_AUX_BLOCK);
        HB_APP_AUX_BLOCK = NULL;
    }
    if (hb_os_heap_largest() < total || !(ram = hb_os_alloc(total)))
        return memory_error(hb_os_heap_largest());
    HB_APP_AUX_BLOCK = ram;
    memset(ram, 0, 0x200000);
    memcpy(ram + addr, demo + 2048, size);
    psx_cpu_init(&cpu, NULL);
    cpu.pc = entry;
    cpu.next_pc = entry + 4;
    psx_gpu_init(&gpu, NULL);
    return NULL;
}
uint8_t psx_bus_read8(psx_bus_t *bus, uint32_t a) {
    (void)bus;
    a &= 0x1fffffff;
    if (a < 0x200000)
        return ram[a];
    if (a - 0x1f800000u < sizeof(scratchpad))
        return scratchpad[a - 0x1f800000u];
    failed = true;
    return 0;
}
uint16_t psx_bus_read16(psx_bus_t *bus, uint32_t a) {
    return psx_bus_read8(bus, a) | ((uint16_t)psx_bus_read8(bus, a + 1) << 8);
}
uint32_t psx_bus_read32(psx_bus_t *bus, uint32_t a) {
    (void)bus;
    a &= 0x1fffffff;
    if (a <= 0x1ffffc)
        return le32(ram + a);
    if (a - 0x1f800000u <= sizeof(scratchpad) - 4)
        return le32(scratchpad + (a - 0x1f800000u));
    if (a == 0x1f801070) {
        if (!irq)
            waiting = true;
        return irq;
    }
    if (a == PSX_GPU_BEGIN || a == PSX_GPU_BEGIN + 4)
        return psx_gpu_read32(&gpu, a - PSX_GPU_BEGIN);
    failed = true;
    return 0;
}
void psx_bus_write8(psx_bus_t *bus, uint32_t a, uint32_t v) {
    (void)bus;
    a &= 0x1fffffff;
    if (a < 0x200000)
        ram[a] = v;
    else if (a - 0x1f800000u < sizeof(scratchpad))
        scratchpad[a - 0x1f800000u] = v;
    else
        failed = true;
}
void psx_bus_write16(psx_bus_t *bus, uint32_t a, uint32_t v) {
    psx_bus_write8(bus, a, v);
    psx_bus_write8(bus, a + 1, v >> 8);
}
void psx_bus_write32(psx_bus_t *bus, uint32_t a, uint32_t v) {
    a &= 0x1fffffff;
    if (a == 0x1f801070) {
        irq &= v;
        return;
    }
    if (a == PSX_GPU_BEGIN || a == PSX_GPU_BEGIN + 4) {
        psx_gpu_write32(&gpu, a - PSX_GPU_BEGIN, v);
        return;
    }
    psx_bus_write16(bus, a, v);
    psx_bus_write16(bus, a + 2, v >> 16);
}
uint32_t psx_bus_get_access_cycles(psx_bus_t *bus) {
    (void)bus;
    return 1;
}
void log_log(int level, const char *file, int line, const char *fmt, ...) {
    (void)file;
    (void)line;
    (void)fmt;
    if (level == LOG_FATAL)
        failed = true;
}
bool core_frame(unsigned keys) {
    if (!ps1_demo) {
        ++callbacks;
        if (callbacks == 1) startup_progress("entering first CPU slice");
        uint32_t started = hb_time_uptime_us();
        bool ok = retail_step_on_stack(keys) && !retail_media_error();
        busy_us += hb_time_uptime_us() - started;
        if (!ok) {
            write_memory_record("core stopped", retail_failed_request(), hb_os_heap_largest(), hb_os_heap_free());
            startup_progress("core stopped");
        } else if (callbacks == 1) {
            startup_progress(nano_frame_pending() ? "first CPU slice yielded" : "first frame emulated");
        }
        return ok;
    }
    irq = 1;
    waiting = false;
    for (int i = 0; i < 4096 && !waiting && !failed; i++)
        psx_cpu_cycle(&cpu);
    if (failed || !waiting)
        return false;
    uint16_t *picture = retail_pixels();
    if (gpu.gpustat & 0x800000u) {
        memset(picture, 0, 320 * 240 * sizeof(*picture));
        return true;
    }
    const uint16_t *src = psx_gpu_get_display_buffer(&gpu);
    for (unsigned y = 0; y < 240; y++)
        for (unsigned x = 0; x < 320; x++) {
            uint16_t v = src[y * 1024 + x], g = (v >> 5) & 31;
            picture[y * 320 + x] = ((v & 31) << 11) | ((g << 1 | g >> 4) << 5) | ((v >> 10) & 31);
        }
    return true;
}
const uint16_t *core_pixels(void) { return retail_pixels(); }
uint8_t *core_battery(size_t *n) {
    *n = 0;
    return NULL;
}
void battery_open(void) {}
bool battery_write(void) { return false; }
