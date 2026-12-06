#include "bridge.h"
#include "../../core.h"
#include "libretro.h"
#ifndef REFERENCE_RUN
#include "../../audio/audio.h"
#endif
#include <string.h>
#ifdef REFERENCE_RUN
#include <stdio.h>
#include <stdarg.h>
static void logger(enum retro_log_level level, const char *format, ...) {
    (void)level;
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
}
#else
static void logger(enum retro_log_level level, const char *format, ...) {
    (void)level;
    (void)format;
}
#endif
static uint16_t picture[320 * 240] __attribute__((aligned(8)));
static bool has_picture;
#include "nano-gl.h"
/* GL test mode reuses the picture buffer for triangle lists. */
int nano_gl_mode;
struct nano_gl_frame nano_gl_frame;
void *nano_gl_buffer(void) { return picture; }
nano_gl_batch_t nano_gl_batches[2][NANO_GL_MAX_BATCHES];
/* Slot 2's buffer is save scratch only while a save is written. */
extern uint8_t Mcd2Data[];
uint16_t *nano_gl_scratch(void) { return (uint16_t *)Mcd2Data; }
static unsigned video_frames;
#ifdef NANO_BEACH_TEST
static bool changed;
bool beach_video_changed(void) {
    bool result = changed;
    changed = false;
    return result;
}
#endif
bool retail_has_picture(void) { return has_picture; }
unsigned retail_video_frames(void) { return video_frames; }
static unsigned keys, period;
static bool environment(unsigned cmd, void *value) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)value)->log = logger;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)value = true;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)value == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)value = false;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = value;
        if (!strcmp(v->key, "pcsx_rearmed_bios"))
            v->value = "HLE";
        else if (!strcmp(v->key, "pcsx_rearmed_memcard1"))
            v->value = "libretro";
        else if (!strcmp(v->key, "pcsx_rearmed_memcard2"))
            v->value = "none";
        else if (!strcmp(v->key, "pcsx_rearmed_scale_hires"))
            v->value = "enabled";
        else if (!strcmp(v->key, "pcsx_rearmed_drc") || !strcmp(v->key, "pcsx_rearmed_frameskip"))
            v->value = "disabled";
        else {
            v->value = NULL;
            return false;
        }
        return true;
    }
    default:
        return false;
    }
}
static void video(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!data || !w || !h || pitch < w * 2u)
        return;
    ++video_frames;
    if (nano_gl_mode) {
        if (nano_gl_frame.count) has_picture = true;
        return;
    }
#ifdef NANO_BEACH_TEST
    for (unsigned y = 0; !changed && y < 240; ++y) {
        const uint16_t *row = (const uint16_t *)((const uint8_t *)data + (y * h / 240) * pitch);
        if (w == 320) changed = memcmp(picture + y * 320, row, 640) != 0;
        else for (unsigned x = 0; !changed && x < 320; ++x)
            changed = picture[y * 320 + x] != row[x * w / 320];
    }
#endif
    if (w == 320 && h == 240 && pitch == 640)
        memcpy(picture, data, sizeof(picture));
    else for (unsigned y = 0; y < 240; y++) {
        const uint16_t *row = (const uint16_t *)((const uint8_t *)data + (y * h / 240) * pitch);
        if (w == 320)
            memcpy(picture + y * 320, row, 640);
        else
            for (unsigned x = 0; x < 320; x++)
                picture[y * 320 + x] = row[x * w / 320];
    }
    if (!has_picture)
        for (unsigned i = 0; i < 320 * 240; ++i)
            if (picture[i]) {
                has_picture = true;
                break;
            }
}
static void audio(int16_t a, int16_t b) {
#ifndef REFERENCE_RUN
    int16_t pair[2] = {a, b};
    nano_audio_samples(pair, 1, 44100);
#else
    (void)a; (void)b;
#endif
}
static size_t batch(const int16_t *p, size_t n) {
#ifndef REFERENCE_RUN
    nano_audio_samples(p, n, 44100);
#else
    (void)p;
#endif
    return n;
}
static void poll(void) {}
static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
    static const unsigned map[16] = {
        [RETRO_DEVICE_ID_JOYPAD_UP] = UP,         [RETRO_DEVICE_ID_JOYPAD_DOWN] = DOWN,
        [RETRO_DEVICE_ID_JOYPAD_LEFT] = LEFT,     [RETRO_DEVICE_ID_JOYPAD_RIGHT] = RIGHT,
        [RETRO_DEVICE_ID_JOYPAD_B] = PS_CROSS,    [RETRO_DEVICE_ID_JOYPAD_Y] = PS_SQUARE,
        [RETRO_DEVICE_ID_JOYPAD_A] = PS_CIRCLE,   [RETRO_DEVICE_ID_JOYPAD_X] = PS_TRIANGLE,
        [RETRO_DEVICE_ID_JOYPAD_L] = PS_L1,       [RETRO_DEVICE_ID_JOYPAD_R] = PS_R1,
        [RETRO_DEVICE_ID_JOYPAD_L2] = PS_L2,      [RETRO_DEVICE_ID_JOYPAD_R2] = PS_R2,
        [RETRO_DEVICE_ID_JOYPAD_SELECT] = SELECT, [RETRO_DEVICE_ID_JOYPAD_START] = START};
    return !port && device == RETRO_DEVICE_JOYPAD && !index && id < 16 && (keys & map[id]);
}
bool retail_boot(const char *path) {
    struct retro_game_info game = {.path = path};
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample(audio);
    retro_set_audio_sample_batch(batch);
    retro_set_input_poll(poll);
    retro_set_input_state(input);
    retro_init();
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    if (!retro_load_game(&game))
        return false;
    period = retro_get_region() == RETRO_REGION_PAL ? 20000 : 16683;
    return true;
}
void retail_step(unsigned pad) {
    keys = pad;
    retro_run();
}
unsigned retail_period(void) { return period; }
uint8_t *retail_card_data(void) {
    return retro_get_memory_size(RETRO_MEMORY_SAVE_RAM) == 128 * 1024
               ? retro_get_memory_data(RETRO_MEMORY_SAVE_RAM) : NULL;
}
uint16_t *retail_pixels(void) { return picture; }
