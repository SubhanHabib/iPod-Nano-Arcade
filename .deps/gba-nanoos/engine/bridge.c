/* gpSP <-> NanoOS host. Compiled with gpSP's flags (ARM, newlib headers);
 * the host side (gba_main.c) only sees gba_core.h. Under NanoOS the game
 * runs privileged with the MMU on, so the dynarec syncs its caches with
 * plain CP15 ops: no firmware service, no eviction sleds. */
#include "common.h"
#include <streams/file_stream.h>
#include <time.h>
#include "../src/gba_core.h"

int dynarec_enable = 1, sprite_limit = 1;
boot_mode selected_boot_mode = boot_game;
u32 netplay_client_id, netplay_num_clients;
u32 skip_next_frame, idle_loop_target_pc = ~0u;
u32 translation_gate_target_pc[MAX_TRANSLATION_GATES], translation_gate_targets;
static uint16_t screen[GBA_SCREEN_BUFFER_SIZE / 2];
static size_t cart_size, position;
static bool read_failed;
static unsigned keys;
unsigned gba_frames, gba_cache_syncs;

/* ---- newlib odds gpSP references; nothing here prints or keeps time ---- */
static int err_value;
int *__errno(void) { return &err_value; }
static struct _reent reent0;
struct _reent *_impure_ptr = &reent0;
int sscanf(const char *s, const char *f, ...) { (void)s; (void)f; return 0; }
time_t time(time_t *t) { if (t) *t = 0; return 0; }
struct tm *localtime(const time_t *t) { static struct tm tm0; (void)t; tm0.tm_mday = 1; tm0.tm_year = 100; return &tm0; }

/* ---- the one cartridge stream ---- */
RFILE *filestream_open(const char *path, unsigned mode, unsigned hints) {
    (void)mode; (void)hints;
    if (strcmp(path, "nano.gba")) return NULL;
    position = 0;
    return (RFILE *)&position;
}
int64_t filestream_get_size(RFILE *f) { (void)f; return cart_size; }
int64_t filestream_seek(RFILE *f, int64_t offset, int origin) {
    (void)f;
    int64_t target = offset + (origin == SEEK_END ? (int64_t)cart_size : origin == SEEK_CUR ? (int64_t)position : 0);
    if (target < 0 || target > (int64_t)cart_size) return -1;
    position = (size_t)target;
    return position;
}
int64_t filestream_read(RFILE *f, void *dest, int64_t length) {
    (void)f;
    if (length < 0) return -1;
    size_t n = length > (int64_t)(cart_size - position) ? cart_size - position : (size_t)length;
    if (!gba_host_cart_read(position, dest, n)) { read_failed = true; return 0; }
    position += n;
    return n;
}
int filestream_close(RFILE *f) { (void)f; return 0; }

/* ---- dynarec cache sync: clean D to PoU, invalidate I and the branch predictor ---- */
void __clear_cache(void *begin, void *end) {
    uintptr_t a = (uintptr_t)begin & ~(uintptr_t)31, e = (uintptr_t)end;
    ++gba_cache_syncs;
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" : : "r"(p) : "memory");
    __asm__ volatile("dsb" : : : "memory");
    for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" : : "r"(p) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 6\n dsb\n isb" : : "r"(0) : "memory");
}

void netpacket_poll_receive(void) {}
void netpacket_send(uint16_t client, const void *data, size_t length) { (void)client; (void)data; (void)length; }
void set_fastforward_override(bool enable) { (void)enable; }
static int16_t controls(unsigned port, unsigned device, unsigned index, unsigned id) {
    (void)port; (void)device; (void)index;
    return id == RETRO_DEVICE_ID_JOYPAD_MASK ? keys : (keys >> id) & 1;
}

extern u32 gamepak_buffer_count;
const char *gba_core_start(size_t rom_size, int use_dynarec) {
    cart_size = rom_size;
    init_gamepak_buffer();
    if (!gamepak_buffer_count) return "ROM cache unavailable";
    dynarec_enable = use_dynarec;
    gba_screen_pixels = screen;
    libretro_supports_bitmasks = true;
    retro_set_input_state(controls);
    init_sound();
    memcpy(bios_rom, open_gba_bios_rom, sizeof(bios_rom));
    memset(gamepak_backup, 0xff, sizeof(gamepak_backup));
    if (load_gamepak(NULL, "nano.gba", FEAT_DISABLE, FEAT_DISABLE, SERIAL_MODE_DISABLED)) return "cartridge error";
    if (read_failed) return "cartridge read failed";
    reset_gba();
    return NULL;
}

int gba_core_frame(unsigned pad, int16_t *samples, unsigned max_frames, unsigned *got, unsigned *rate) {
    keys = 0;
    if (pad & GBA_A) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_A;
    if (pad & GBA_B) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_B;
    if (pad & GBA_LEFT) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
    if (pad & GBA_RIGHT) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
    if (pad & GBA_UP) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_UP;
    if (pad & GBA_DOWN) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
    if (pad & GBA_START) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_START;
    if (pad & GBA_SELECT) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_SELECT;
    if (pad & GBA_L) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_L;
    if (pad & GBA_R) keys |= 1u << RETRO_DEVICE_ID_JOYPAD_R;
    update_input();
    rumble_frame_reset();
    clear_gamepak_stickybits();
    if (dynarec_enable) execute_arm_translate(execute_cycles);
    else execute_arm(execute_cycles);
    *got = sound_read_samples(samples, max_frames);
    *rate = sound_frequency;
    ++gba_frames;
    return !read_failed;
}

const uint16_t *gba_core_pixels(void) { return screen; }
void gba_core_state(uint32_t out[6]) {
    out[0] = reg[REG_PC]; out[1] = reg[REG_CPSR]; out[2] = gba_cache_syncs;
    out[3] = (uint32_t)((uintptr_t)rom_translation_ptr - (uintptr_t)rom_translation_cache);
    out[4] = (uint32_t)((uintptr_t)ram_translation_ptr - (uintptr_t)ram_translation_cache);
    out[5] = gamepak_buffer_count;
}
/* The save as other emulators keep it: 512 B or 8 KiB EEPROM (kept past the flash here), 32 KiB
 * SRAM, 64 or 128 KiB flash. A game without a known type shows it at its first access. */
extern u32 backup_type, backup_type_reset, flash_bank_cnt, eeprom_size;
uint8_t *gba_core_save(uint32_t loaded, uint32_t *size) {
    u32 type = backup_type != BACKUP_UNKN ? backup_type : backup_type_reset;
    if (type == BACKUP_EEPROM) {
        *size = eeprom_size != EEPROM_512_BYTE || loaded > 512u ? 0x2000u : 0x200u;
        return gamepak_backup + 0x20000;
    }
    *size = type == BACKUP_SRAM ? 0x8000u : type != BACKUP_FLASH ? 0 : flash_bank_cnt == FLASH_SIZE_128KB ? 0x20000u : 0x10000u;
    return gamepak_backup;
}
void gba_core_save_place(const uint8_t *data, uint32_t size) {
    if (size <= 0x2000u) memcpy(gamepak_backup + 0x20000, data, size);
    else memcpy(gamepak_backup, data, size > 0x20000u ? 0x20000u : size);
}
