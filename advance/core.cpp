#include "../core.h"
#include "globals.h"
#include "../audio/audio.h"
extern long soundSampleRate;
#include "gba.h"
#include <string.h>
extern "C" const uint8_t demo[], demo_end[];
const unsigned screen_width = 240, screen_height = 160, stride = 256;
const bool shoulders = true, ps1_demo = false;
static uint8_t video_ram[0x20000], work_ram[0x40000], bios_buffer[0x4000], save[LIBRETRO_SAVE_BUF_LEN];
static uint16_t screen[2 * 256 * 160];
uint32_t advance_rom_mask, advance_rom_length;
static bool complete;
extern bool fs_draw;
void systemDrawScreen() { complete = true; }
void systemMessage(const char *, ...) {}
void systemOnWriteDataToSoundBuffer(int16_t *samples, int count) {
    nano_audio_samples(samples, count / 2, soundSampleRate);
}
extern "C" void nano_constructors(void);
#ifdef NANO_GBA_THUMB_JIT
extern "C" void nano_jit_start();
#endif
const char *core_start() {
#ifdef NANO_GBA_THUMB_JIT
    nano_jit_start();
#endif
    nano_constructors();
    size_t length, capacity;
    const char *error = load_cart("/Data/Advance/Game.gba", demo, demo_end - demo, 192, 32 * 1024 * 1024,
                                  &rom, &length, &capacity);
    if (error)
        return error;
    if (rom[0xb2] != 0x96)
        return "Invalid GBA cartridge";
    advance_rom_mask = capacity - 1;
    advance_rom_length = length;
    vram = video_ram;
    workRAM = work_ram;
    bios = bios_buffer;
    pix = screen;
    libretro_save_buf = save;
    memset(save, 0xff, sizeof(save));
    if (!CPUSetupBuffers())
        return "GBA memory setup failed";
    CPUInit(nullptr, false);
    CPUReset();
    return nullptr;
}
bool core_frame(unsigned p) {
    joy = ((p & A) ? 1 : 0) | ((p & B) ? 2 : 0) | ((p & SELECT) ? 4 : 0) | ((p & START) ? 8 : 0) |
          ((p & RIGHT) ? 16 : 0) | ((p & LEFT) ? 32 : 0) | ((p & UP) ? 64 : 0) | ((p & DOWN) ? 128 : 0) |
          (p & (R | L));
    UpdateJoypad();
    fs_draw = true;
    complete = false;
    for (unsigned i = 0; i < 200 && !complete; i++)
        CPULoop();
    return complete;
}
const uint16_t *core_pixels() { return screen; }
uint8_t *core_battery(size_t *n) {
    *n = sizeof(save);
    return save;
}
