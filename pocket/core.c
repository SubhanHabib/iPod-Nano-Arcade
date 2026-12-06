#include "../core.h"
#include "handheld.h"
#include "minigb_apu.h"
#include "../audio/audio.h"
static struct minigb_apu_ctx apu;
static audio_sample_t samples[AUDIO_SAMPLES_TOTAL];
uint8_t audio_read(uint16_t addr) { return minigb_apu_audio_read(&apu, addr); }
void audio_write(uint16_t addr, uint8_t v) { minigb_apu_audio_write(&apu, addr, v); }
#include "hb_sdk.h"
#include "hb_heap.h"
#include "../library.h"
#include "../battery.h"
#include <string.h>
extern const uint8_t demo[], demo_end[];
const unsigned screen_width = 160, screen_height = 144, stride = 160;
const bool shoulders = false, ps1_demo = false;
uint16_t handheld_rgb565[144][160];
static uint32_t work[65536 / 4];
static uint8_t ram[128 * 1024], *rom;
static size_t length;
enum { CHUNK = 65536 };
static uint8_t *chunks[(8 * 1024 * 1024) / CHUNK];
extern bool nano_disc_open(const char *path);
extern uint32_t nano_disc_read(void *dest, uint32_t length);
extern void nano_disc_close(void);
static uint8_t read_byte(unsigned index) { return index < length ? rom[index] : 0xff; }
static uint8_t read_chunk(unsigned index) {
    return index < length ? chunks[index / CHUNK][index % CHUNK] : 0xff;
}
static int free_chunks(void) {
    for (unsigned i=0; i<sizeof(chunks)/sizeof(*chunks) && chunks[i]; ++i) {
        hb_os_free(chunks[i]);
        chunks[i] = NULL;
    }
    return 1;
}
static const char *load_chunks(const char *path) {
    if (!nano_disc_open(path)) return "Cartridge open failed";
    const char *error = NULL;
    uint32_t hash = 2166136261u;
    for (unsigned offset=0; offset<length; offset+=CHUNK) {
        unsigned size = length-offset < CHUNK ? length-offset : CHUNK;
        uint8_t *block = hb_os_alloc(size);
        if (!block) { error = "Cartridge exceeds free RAM"; break; }
        chunks[offset/CHUNK] = block;
        if (nano_disc_read(block,size) != size) { error = "Cartridge read failed"; break; }
        for (unsigned i=0; i<size; ++i) hash = (hash ^ block[i]) * 16777619u;
    }
    nano_disc_close();
    if (error) free_chunks();
    else {
        hb_shared->prepare_unload = free_chunks;
        nano_battery_key(hash);
    }
    return error;
}
const char *core_start(void) {
    size_t capacity;
    const char *path =
        hb_fs_exists("/Data/Pocket/Game.gbc") ? "/Data/Pocket/Game.gbc" : "/Data/Pocket/Game.gb";
    const char *selected = nano_library_cart(path);
    length = hb_fs_size(selected);
    bool segmented = length > hb_os_heap_largest() && length <= 8 * 1024 * 1024 && length >= 32768;
    const char *error = segmented ? load_chunks(selected) :
        load_cart(path, demo, demo_end - demo, 32768, 8 * 1024 * 1024, &rom, &length, &capacity);
    if (error)
        return error;
    minigb_apu_audio_init(&apu);
    error = handheld_start(work, segmented ? chunks[0] : rom, length, segmented ? read_chunk : read_byte);
    if (error)
        return error;
    if (handheld_ram_size() > sizeof(ram))
        return "Cartridge RAM too large";
    memset(ram, 0xff, handheld_ram_size());
    handheld_attach_ram(ram);
    return NULL;
}
bool core_frame(unsigned keys) { bool ok = handheld_frame((uint8_t)keys, true);
    minigb_apu_audio_callback(&apu, samples);
    nano_audio_samples(samples, AUDIO_SAMPLES, AUDIO_SAMPLE_RATE);
    return ok; }
const uint16_t *core_pixels(void) { return &handheld_rgb565[0][0]; }
uint8_t *core_battery(size_t *n) {
    *n = handheld_ram_size();
    return ram;
}
