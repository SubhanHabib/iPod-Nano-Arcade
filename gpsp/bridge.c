#include "common.h"
#include <streams/file_stream.h>
#include "../core.h"
#include "../audio/audio.h"

extern void hb_icache_invalidate(uint32_t, uint32_t);
extern bool hb_fs_exists(const char *);
extern const uint8_t demo[], demo_end[];
int dynarec_enable = 1, sprite_limit = 1;
boot_mode selected_boot_mode = boot_game;
u32 netplay_client_id, netplay_num_clients;
u32 skip_next_frame, idle_loop_target_pc = ~0u;
u32 translation_gate_target_pc[MAX_TRANSLATION_GATES], translation_gate_targets;
const unsigned screen_width = 240, screen_height = 160, stride = GBA_SCREEN_PITCH;
const bool shoulders = true, ps1_demo = false;
static uint16_t screen[GBA_SCREEN_BUFFER_SIZE/2];
extern bool gpsp_testing(void), gpsp_test_interpreter(void);
extern uint32_t nano_battery_cart_id(void);
extern void gpsp_snapshot(const uint32_t *, unsigned, bool);
extern const char *gpsp_cart_open(size_t *size);
extern bool gpsp_cart_read(size_t offset, void *dest, size_t length);
static bool read_failed;
static size_t cart_size, position;
static unsigned keys;
extern u32 gamepak_buffer_count;
unsigned gpsp_frames;

// The trial exposes one cartridge stream, backed by the normal Nano ROM loader.
RFILE *filestream_open(const char *path, unsigned mode, unsigned hints) {
    (void)mode; (void)hints;
    if (strcmp(path,"nano.gba")) return NULL;
    position=0;
    return (RFILE*)&position;
}
int64_t filestream_get_size(RFILE *f) { (void)f; return cart_size; }
int64_t filestream_seek(RFILE *f,int64_t offset,int origin) {
    (void)f;
    int64_t target=offset+(origin==SEEK_END?cart_size:origin==SEEK_CUR?position:0);
    if (target<0 || target>(int64_t)cart_size) return -1;
    position=(size_t)target;
    return position;
}
int64_t filestream_read(RFILE *f,void *dest,int64_t length) {
    (void)f;
    if (length<0) return -1;
    size_t n=length>(int64_t)(cart_size-position)?cart_size-position:(size_t)length;
    if (!gpsp_cart_read(position, dest, n)) { read_failed = true; return 0; }
    position+=n;
    return n;
}
int filestream_close(RFILE *f) { (void)f; return 0; }
/* Dynarec cache sync. The firmware svc #70 selector 7 (hb_icache_invalidate)
   is the OS's D-cache clean; it may leave stale I-cache lines, and user mode
   cannot issue CP15 cache ops. Default: SVC, then evict the I-cache by running
   a 128 KiB code sled (icache-evict.S). /Data/Advance/gpsp-cache.txt picks:
     "svc"  - SVC only (run 6 behaviour)
     "cp15" - SVC + CP15 by-line ops (only when not in user mode)
     "evN"  - SVC + N sled passes (1-9, default 6)
     "all"  - also clean the whole translated range on every sync
   The SVC is called per 4 KiB page on a 64-byte-aligned range, then the
   D-cache is evicted by reading the sled (gpsp-no-devict.txt turns that off). */
extern uint32_t hb_fs_size(const char *);
extern bool hb_fs_write(const char *, const void *, uint32_t);
extern bool hb_fs_remove(const char *);
extern uint32_t hb_fs_read_chunked(const char *, void *, uint32_t);
extern void nano_icache_evict(unsigned passes);
static bool cache_cp15;
static unsigned cache_evict = 6;
static unsigned cache_syncs;
static uintptr_t sync_begin, sync_end;
static unsigned cache_wraps;
static void jit_progress(const char *stage);
extern void nano_dcache_evict(unsigned passes);
static unsigned dcache_evict = 8;
static bool cache_all;
/* Firmware D-clean, 64-byte aligned at both ends and split at every 4 KiB
   page, in case the service only handles one page or one aligned span. */
static void svc_clean(uintptr_t a, uintptr_t e) {
    a &= ~(uintptr_t)63;
    e = (e + 63) & ~(uintptr_t)63;
    while (a < e) {
        uintptr_t next = (a + 4096) & ~(uintptr_t)4095;
        if (next > e) next = e;
        hb_icache_invalidate(a, next - a);
        a = next;
    }
}
void __clear_cache(void *begin, void *end) {
    /* No file writes here: synced flash writes inside a translation burst
       (2-4 per sync) were the common factor in runs 11 and 12, which died
       after ~40 writes. Sync details are kept in RAM and logged per frame. */
    {   /* Count reuse of either cache (ROM or RAM) after gpSP flushes it. */
        static uintptr_t rom_end, ram_end;
        bool rom = (uintptr_t)begin >= (uintptr_t)rom_translation_cache;
        uintptr_t *last = rom ? &rom_end : &ram_end;
        if ((uintptr_t)begin < *last) ++cache_wraps;
        *last = (uintptr_t)end;
    }
    sync_begin = (uintptr_t)begin; sync_end = (uintptr_t)end;
    ++cache_syncs;
    if (cache_all) {
        /* gpsp-cache.txt "all": clean every byte translated so far. */
        svc_clean((uintptr_t)rom_translation_cache, (uintptr_t)rom_translation_ptr);
        svc_clean((uintptr_t)ram_translation_cache, (uintptr_t)ram_translation_ptr);
    }
    svc_clean((uintptr_t)begin, (uintptr_t)end);
    nano_dcache_evict(dcache_evict);
    if (cache_cp15) {
        uintptr_t a = (uintptr_t)begin & ~(uintptr_t)31, e = (uintptr_t)end;
        for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" : : "r"(p) : "memory");
        __asm__ volatile("dsb" : : : "memory");
        for (uintptr_t p = a; p < e; p += 32) __asm__ volatile("mcr p15, 0, %0, c7, c5, 1" : : "r"(p) : "memory");
        __asm__ volatile("mcr p15, 0, %0, c7, c5, 6\n dsb\n isb" : : "r"(0) : "memory");
    }
    nano_icache_evict(cache_evict);
    __asm__ volatile("dsb\n isb" : : : "memory");
}
/* Dynarec progress, rewritten before each risky step so a crash leaves the
   last stage reached: stage, frame, cache syncs, CPU mode (0x10 = user). */
static unsigned stage_files;
static void jit_progress(const char *stage) {
    char text[320];
    unsigned n = 0, mode;
    __asm__ volatile("mrs %0, cpsr" : "=r"(mode));
    uint32_t v[16] = {gpsp_frames, cache_syncs, cache_wraps, mode & 31, cache_cp15, cache_evict, dcache_evict, cache_all,
                     reg[REG_PC], reg[REG_CPSR], (uint32_t)(sync_begin - (uintptr_t)rom_translation_cache), (uint32_t)(sync_end - sync_begin),
                     (uint32_t)((uintptr_t)rom_translation_ptr - (uintptr_t)rom_translation_cache), (uint32_t)((uintptr_t)ram_translation_ptr - (uintptr_t)ram_translation_cache),
                     (uint32_t)(uintptr_t)rom_translation_cache, (uint32_t)(uintptr_t)&jit_progress};
    static const char *const names[16] = {" frame=", " syncs=", " wraps=", " cpu_mode=", " cp15=", " evict=", " devict=", " all=", " gba_pc=", " gba_cpsr=", " sync_off=", " sync_len=", " rom_fill=", " ram_fill=", " tcache=", " code="};
    while (*stage && n < 60) text[n++] = *stage++;
    for (int i = 0; i < 16; ++i) {
        for (const char *q = names[i]; *q; ++q) text[n++] = *q;
        char d[10]; int k = 0; uint32_t x = v[i];
        do { d[k++] = (char)('0' + x % 10); x /= 10; } while (x);
        while (k) text[n++] = d[--k];
    }
    text[n++] = '\n';
    /* Keep every stage so the file shows the whole path, not just the last write. */
    static char history[4096];
    static unsigned used;
    if (used + n > sizeof(history)) used = 0;
    memcpy(history + used, text, n);
    used += n;
    hb_fs_write("/Data/Advance/jit-progress.txt", history, used);
    /* A rewritten, growing file may not survive an OS crash (only newly
       created files did on the Nano), so each stage also gets its own new
       file: jit-s00.txt, jit-s01.txt, ... The highest number is the last
       stage reached. */
    if (stage_files < 100) {
        char name[] = "/Data/Advance/jit-s00.txt";
        name[19] = (char)('0' + stage_files / 10);
        name[20] = (char)('0' + stage_files % 10);
        ++stage_files;
        hb_fs_write(name, text, n);
    }
}
void netpacket_poll_receive(void) {}
void netpacket_send(uint16_t client,const void *data,size_t length) { (void)client; (void)data; (void)length; }
void set_fastforward_override(bool enable) { (void)enable; }
static int16_t controls(unsigned port,unsigned device,unsigned index,unsigned id) {
    (void)port; (void)device; (void)index;
    return id==RETRO_DEVICE_ID_JOYPAD_MASK?keys:(keys>>id)&1;
}
extern bool nano_fastmem;
extern bool gpsp_cart_keep;
const char *core_start(void) {
    for (unsigned i = 0; i < 100; ++i) {
        char name[] = "/Data/Advance/jit-s00.txt";
        name[19] = (char)('0' + i / 10);
        name[20] = (char)('0' + i % 10);
        if (hb_fs_exists(name)) hb_fs_remove(name);
    }
    /* A/B switches for run-7 bisecting. */
    nano_fastmem = !hb_fs_exists("/Data/Advance/no-fastmem.txt");
    gpsp_cart_keep = !hb_fs_exists("/Data/Advance/no-cart-keep.txt");
    init_gamepak_buffer();
    if (!gamepak_buffer_count) return "gpSP ROM cache unavailable";
    const char *err = gpsp_cart_open(&cart_size);
    if (err) return err;
    dynarec_enable = gpsp_testing() ? !gpsp_test_interpreter() : !hb_fs_exists("/Data/Advance/gpsp-interpreter.txt");
    if (dynarec_enable && !gpsp_testing()) {
        /* Crash fallback: jit-armed.txt is written before the dynarec runs and
           removed after 600 good frames. If it is still there at launch, the
           last dynarec run died: use the interpreter. gpsp-dynarec-retry.txt
           forces one more try (it is consumed). */
        if (hb_fs_exists("/Data/Advance/gpsp-dynarec-retry.txt")) {
            hb_fs_remove("/Data/Advance/gpsp-dynarec-retry.txt");
            hb_fs_remove("/Data/Advance/jit-armed.txt");
        }
        if (hb_fs_exists("/Data/Advance/jit-armed.txt")) {
            dynarec_enable = 0;
            hb_fs_write("/Data/Advance/jit-fallback.txt", "dynarec crashed last launch; using the interpreter\n", 51);
        } else {
            hb_fs_write("/Data/Advance/jit-armed.txt", "dynarec running\n", 16);
        }
    }
    if (hb_fs_exists("/Data/Advance/gpsp-no-devict.txt")) dcache_evict = 0;
    if (dynarec_enable && hb_fs_size("/Data/Advance/gpsp-cache.txt") >= 3) {
        char mode[4] = {0};
        hb_fs_read_chunked("/Data/Advance/gpsp-cache.txt", mode, 4);
        if (!memcmp(mode, "svc", 3)) cache_evict = 0;
        else if (!memcmp(mode, "cp15", 4)) cache_cp15 = true, cache_evict = 0;
        else if (!memcmp(mode, "all", 3)) cache_all = true;
        else if (mode[0] == 'e' && mode[1] == 'v' && mode[2] >= '1' && mode[2] <= '9') cache_evict = (unsigned)(mode[2] - '0');
        unsigned cpsr;
        __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
        if ((cpsr & 31) == 16 && cache_cp15) cache_cp15 = false, cache_evict = 6; /* CP15 ops trap in user mode */
    }
    jit_progress("core_start");
    gba_screen_pixels=screen;
    libretro_supports_bitmasks=true;
    retro_set_input_state(controls);
    init_sound();
    memcpy(bios_rom,open_gba_bios_rom,sizeof(bios_rom));
    memset(gamepak_backup,0xff,sizeof(gamepak_backup));
    jit_progress("load_gamepak");
    if(load_gamepak(NULL,"nano.gba",FEAT_DISABLE,FEAT_DISABLE,SERIAL_MODE_DISABLED)) return "gpSP cartridge error";
    jit_progress("reset_gba");
    if (read_failed) return "Cartridge read failed";
    reset_gba();
    jit_progress("reset done");
    return NULL;
}
bool core_frame(unsigned pad) {
    keys=((pad&A)?1u<<RETRO_DEVICE_ID_JOYPAD_A:0)|((pad&B)?1u<<RETRO_DEVICE_ID_JOYPAD_B:0)|
        ((pad&LEFT)?1u<<RETRO_DEVICE_ID_JOYPAD_LEFT:0)|((pad&RIGHT)?1u<<RETRO_DEVICE_ID_JOYPAD_RIGHT:0)|
        ((pad&UP)?1u<<RETRO_DEVICE_ID_JOYPAD_UP:0)|((pad&DOWN)?1u<<RETRO_DEVICE_ID_JOYPAD_DOWN:0)|
        ((pad&START)?1u<<RETRO_DEVICE_ID_JOYPAD_START:0)|((pad&SELECT)?1u<<RETRO_DEVICE_ID_JOYPAD_SELECT:0)|
        ((pad&L)?1u<<RETRO_DEVICE_ID_JOYPAD_L:0)|((pad&R)?1u<<RETRO_DEVICE_ID_JOYPAD_R:0);
    update_input();
    rumble_frame_reset();
    clear_gamepak_stickybits();
    if (gpsp_frames < 4 || (gpsp_frames % 10 == 0 && gpsp_frames <= 600)) jit_progress("before frame");
    if(dynarec_enable) execute_arm_translate(execute_cycles);
    else execute_arm(execute_cycles);
    if (gpsp_frames < 4) jit_progress("after frame");
    static int16_t samples[2*1280];
    unsigned n=sound_read_samples(samples,1280);
    if(n) nano_audio_samples(samples,n,sound_frequency);
    ++gpsp_frames;
    if (gpsp_frames == 600 && dynarec_enable && !gpsp_testing()) {
        hb_fs_remove("/Data/Advance/jit-armed.txt");
        hb_fs_remove("/Data/Advance/jit-fallback.txt");
    }
    if (gpsp_frames == 97 && gpsp_testing()) {
        extern u8 *gamepak_buffers[];
        uint32_t words[] = {
            cart_size, nano_battery_cart_id(), reg[REG_PC], reg[REG_CPSR], reg[REG_SP],
            io_registers[0], frame_counter, execute_cycles, (uintptr_t)rom_translation_ptr - (uintptr_t)rom_translation_cache,
            (uintptr_t)screen, (uintptr_t)gamepak_buffers[0], *(u32 *)gamepak_buffers[0], *(u32 *)bios_rom,
            io_registers[0x200/2], io_registers[0x208/2], screen[240*80+120]
        };
        gpsp_snapshot(words, sizeof(words), !dynarec_enable);
    }
    return !read_failed;
}
const uint16_t *core_pixels(void) { return screen; }
// Byte-compatible with the two existing 44VBA journal slots, including EEPROM.
uint8_t *core_battery(size_t *size) {
    *size = sizeof(gamepak_backup);
    return gamepak_backup;
}
