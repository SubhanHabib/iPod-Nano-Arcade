/* Walnut-CGB (Game Boy / Game Boy Color, MIT) + MiniGB APU <-> NanoOS host.
 * Built as ARM code with newlib headers; the host only sees gb_core.h. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "minigb_apu.h"

static struct minigb_apu_ctx apu;
uint8_t audio_read(uint16_t addr) { return minigb_apu_audio_read(&apu, addr); }
void audio_write(uint16_t addr, uint8_t v) { minigb_apu_audio_write(&apu, addr, v); }
#define ENABLE_SOUND 1
struct gb_s;
#include "walnut_cgb.h"
#include "../src/gb_core.h"

static struct gb_s gb;
static const uint8_t *rom;
static size_t rom_size;
static uint8_t cart_ram[128 * 1024];
static size_t ram_size;
static int dirty, faulted;
static uint32_t picture[GB_W * GB_H] __attribute__((aligned(32)));   /* column-major */
static int16_t samples[2 * 1024];   /* AUDIO_SAMPLES_TOTAL is 1096 */

static uint8_t rom_read(struct gb_s *g, const uint_fast32_t a) { (void)g; return a < rom_size ? rom[a] : 0xff; }
static uint16_t rom_read16(struct gb_s *g, const uint_fast32_t a) {
    (void)g;
    if (a + 1 >= rom_size) return 0xffff;
    return (uint16_t)(rom[a] | rom[a + 1] << 8);
}
static uint32_t rom_read32(struct gb_s *g, const uint_fast32_t a) {
    (void)g;
    if (a + 3 >= rom_size) return 0xffffffffu;
    return rom[a] | (uint32_t)rom[a + 1] << 8 | (uint32_t)rom[a + 2] << 16 | (uint32_t)rom[a + 3] << 24;
}
static uint8_t ram_read(struct gb_s *g, const uint_fast32_t a) { (void)g; return a < ram_size ? cart_ram[a] : 0xff; }
static void ram_write(struct gb_s *g, const uint_fast32_t a, const uint8_t v) {
    (void)g;
    if (a < ram_size && cart_ram[a] != v) { cart_ram[a] = v; dirty = 1; }
}
static void fault(struct gb_s *g, const enum gb_error_e e, const uint16_t addr) { (void)g; (void)e; (void)addr; faulted = 1; }

static inline uint32_t argb565(uint32_t p) {
    uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
    return 0xff000000u | (r << 19 | (r >> 2) << 16) | (g << 10 | (g >> 4) << 8) | (b << 3 | b >> 2);
}
/* DMG shades: the soft green-grey of the Arcade's Pocket core */
static const uint32_t mono[4] = {0xffe0ecc8u, 0xff98a868u, 0xff4c6838u, 0xff183820u};
static void line(struct gb_s *g, const uint8_t *px, const uint_fast8_t y) {
    if (y >= GB_H) return;
    uint32_t *o = picture + y;
    if (g->cgb.cgbMode) {
        uint32_t pal[64];
        for (unsigned i = 0; i < 64; ++i) pal[i] = argb565(g->cgb.fixPalette[i]);
        for (unsigned x = 0; x < GB_W; ++x, o += GB_H) *o = pal[px[x] & 63];
    } else {
        for (unsigned x = 0; x < GB_W; ++x, o += GB_H) *o = mono[px[x] & 3];
    }
}

const char *gb_core_start(const uint8_t *r, size_t size) {
    if (size < 0x8000 || size > 8u * 1024 * 1024) return "Not a Game Boy cartridge (size)";
    rom = r; rom_size = size;
    memset(&gb, 0, sizeof gb);
    ram_size = 0; dirty = faulted = 0;
    minigb_apu_audio_init(&apu);
    enum gb_init_error_e e = gb_init(&gb, rom_read, rom_read16, rom_read32, ram_read, ram_write, fault, NULL);
    if (e == GB_INIT_CARTRIDGE_UNSUPPORTED) return "Unsupported cartridge type";
    if (e != GB_INIT_NO_ERROR) return "Bad cartridge header checksum";
    if (gb_get_save_size_s(&gb, &ram_size) || ram_size > sizeof cart_ram) return "Cartridge RAM too large";
    memset(cart_ram, 0xff, sizeof cart_ram);
#ifdef WALNUT_DMG_STAT_PROFILE
    /* Road Rash needs the monochrome Game Boy's STAT-write interrupt (as in the Arcade's Pocket core) */
    gb.dmg_stat_write = !gb.cgb.cgbMode && !memcmp(r + 0x134, "ROAD RASH", 10);
#endif
    if (gb.mbc == 2) gb.cart_ram = 1;
    if (gb.mbc == 0) gb.enable_cart_ram = 1;
    gb_init_lcd(&gb, line);
    for (unsigned i = 0; i < GB_W * GB_H; ++i) picture[i] = mono[0];
    return NULL;
}
int gb_core_is_color(void) { return gb.cgb.cgbMode != 0; }
unsigned gb_core_frame(unsigned pad) {
    gb.direct.joypad = (uint8_t)~pad;
    gb_run_frame(&gb);
    if (!(gb.hram_io[IO_LCDC] & LCDC_ENABLE)) {
        uint32_t c = gb.cgb.cgbMode ? 0xffffffffu : mono[0];
        for (unsigned i = 0; i < GB_W * GB_H; ++i) picture[i] = c;
    }
    minigb_apu_audio_callback(&apu, samples);
    return (unsigned)faulted;
}
const uint32_t *gb_core_pixels(void) { return picture; }
const int16_t *gb_core_audio(unsigned *frames, unsigned *rate) { *frames = AUDIO_SAMPLES; *rate = AUDIO_SAMPLE_RATE; return samples; }
uint8_t *gb_core_ram(size_t *size) { *size = ram_size; return cart_ram; }
int gb_core_has_battery(void) {
    switch (rom_size > 0x147 ? rom[0x147] : 0) {
    case 0x03: case 0x06: case 0x09: case 0x0d: case 0x0f: case 0x10: case 0x13: case 0x1b: case 0x1e: case 0x22: case 0xff:
        return ram_size > 0;
    default: return 0;
    }
}
int gb_core_ram_dirty(void) { return dirty; }
void gb_core_ram_clean(void) { dirty = 0; }
