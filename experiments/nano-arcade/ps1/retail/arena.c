#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include "hb_heap.h"
#include "hb_reloc.h"
#include "../native/pack.h"
#include "hb_sdk.h"
#include "../../../nano-genesis/freestanding/setjmp.h"
#include "bridge.h"

static uint8_t small_heap[64 * 1024] __attribute__((aligned(8)));
static size_t used, failed_request;
static uint32_t heap_blocks, heap_bytes, heap_peak, heap_largest_request;
uint32_t retail_heap_blocks(void) { return heap_blocks; }
uint32_t retail_heap_bytes(void) { return heap_bytes; }
uint32_t retail_heap_peak(void) { return heap_peak; }
uint32_t retail_heap_largest_request(void) { return heap_largest_request; }
uint32_t retail_small_used(void) { return used; }
uint32_t retail_small_size(void) { return sizeof(small_heap); }
static uint32_t largest_at_failure, free_at_failure;
/* Longer gameplay slices leave more time between NanoApps input callbacks. */
#ifndef NANO_PS1_GAMEPLAY_SLICE_US
#define NANO_PS1_GAMEPLAY_SLICE_US 12000u
#endif
static uint32_t slice_start, slice_budget_us;
int nano_slice_elapsed(void) {
    return (uint32_t)(hb_time_uptime_us() - slice_start) >= slice_budget_us;
}
static jmp_buf escape;
static struct {
    void *ptr;
    size_t size;
} blocks[32];
static uint8_t vram[2 * 1024 * 1024 + 4096] __attribute__((aligned(64)));

static uint8_t sound_ram[512 * 1024 + 16] __attribute__((aligned(16)));
uint8_t *nano_sound_ram(void) { return memset(sound_ram, 0, sizeof(sound_ram)); }
void *nano_vram_calloc(size_t count, size_t bytes) {
    if (!count || bytes > sizeof(vram) / count)
        return NULL;
    return memset(vram, 0, count * bytes);
}
void nano_vram_free(void *ptr) { (void)ptr; }
/* gpulib sizes VRAM for psx_gpu's 2 MiB; dfxvideo uses only the first
   1 MiB after the guard, so GL mode keeps its batch tables at the end. */
#include "nano-gl.h"
nano_gl_batch_t *nano_gl_batch_table(int shown) {
    return (nano_gl_batch_t *)(vram + sizeof(vram)) - (2 - shown) * NANO_GL_MAX_BATCHES;
}
/* RGBA conversion scratch for one 256 x 256 texture, just below the batch tables. */
uint32_t *nano_gl_scratch(void) {
    uintptr_t end = (uintptr_t)nano_gl_batch_table(0) & ~(uintptr_t)63;
    return (uint32_t *)end - 256 * 256;
}
_Static_assert(sizeof(vram) - 1024 * 1024 - 64 * 1024 >= 256 * 256 * 4 + 2 * NANO_GL_MAX_BATCHES * sizeof(nano_gl_batch_t) + 64,
               "VRAM tail too small for GL scratch and batch tables");
void *demo_vram(void) { return vram; }
void *nano_main_ram(void) { return HB_APP_AUX_BLOCK; }
size_t retail_failed_request(void) { return failed_request; }
uint32_t retail_failure_largest(void) { return largest_at_failure; }
uint32_t retail_failure_free(void) { return free_at_failure; }

static void exhausted(size_t n) {
    failed_request = n ? n : 1;
    largest_at_failure = hb_os_heap_largest();
    free_at_failure = hb_os_heap_free();
    errno = ENOMEM;
    longjmp(escape, 1);
}
void *_sbrk(ptrdiff_t increase) {
    if (increase < 0 || (size_t)increase > sizeof(small_heap) - used)
        exhausted(increase);
    void *p = small_heap + used;
    used += increase;
    return p;
}

void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);

static void *large_alloc(size_t n) {
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i) {
        if (blocks[i].ptr)
            continue;
        void *p = hb_os_alloc(n);
        if (!p)
            break;
        blocks[i].ptr = p;
        blocks[i].size = n;
        ++heap_blocks;
        heap_bytes += n;
        if (heap_bytes > heap_peak) heap_peak = heap_bytes;
        if (n > heap_largest_request) heap_largest_request = n;
        return p;
    }
    exhausted(n);
    return NULL;
}
void *__wrap_malloc(size_t n) { return n >= 8192 ? large_alloc(n) : __real_malloc(n); }
void *__wrap_calloc(size_t count, size_t bytes) {
    if (count && bytes > SIZE_MAX / count)
        exhausted(SIZE_MAX);
    size_t n = count * bytes;
    return n >= 8192 ? memset(large_alloc(n), 0, n) : __real_calloc(count, bytes);
}
void __wrap_free(void *p) {
    if (!p)
        return;
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i) {
        if (blocks[i].ptr != p)
            continue;
        blocks[i].ptr = NULL;
        --heap_blocks;
        heap_bytes -= blocks[i].size;
        hb_os_free(p);
        return;
    }
    __real_free(p);
}
void *__wrap_realloc(void *p, size_t n) {
    if (!p)
        return __wrap_malloc(n);
    if (!n) {
        __wrap_free(p);
        return NULL;
    }
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i) {
        if (blocks[i].ptr != p)
            continue;
        if (n <= blocks[i].size)
            return p;
        void *larger = large_alloc(n);
        memcpy(larger, p, blocks[i].size);
        __wrap_free(p);
        return larger;
    }
    return __real_realloc(p, n);
}
const struct nano_block *nano_native_table;
static void *native_arena;
#ifdef NANO_PAL_PAGES
#include "../native/pal/runtime.h"
#endif
static uint32_t native_bytes, pages_bytes;
uint32_t retail_native_bytes(void) { return native_bytes; }
uint32_t retail_pages_bytes(void) { return pages_bytes; }
static void load_optional_blocks(void) {
    extern const void *nano_native_image(void);
    const void *packed = nano_native_image();
    if (!packed) return;
    uint32_t before = hb_os_heap_free();
    const struct nano_block *(*entry)(void) = hb_reloc_load(packed, hb_os_alloc, &native_arena);
    if (entry) nano_native_table = entry();
    native_bytes = before - hb_os_heap_free();
}
static int release_blocks(void) {
#ifdef NANO_PAL_PAGES
    nano_pages_close();
#endif
    nano_native_table = NULL;
    if (native_arena) hb_os_free(native_arena);
    native_arena = NULL;
    retail_close_card();
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i)
        if (blocks[i].ptr) {
            hb_os_free(blocks[i].ptr);
            blocks[i].ptr = NULL;
        }
    heap_blocks = heap_bytes = native_bytes = 0;
    return 1;
}
void _exit(int status) {
    (void)status;
    longjmp(escape, 1);
    __builtin_unreachable();
}
int _kill(int pid, int sig) {
    (void)pid;
    (void)sig;
    errno = EINVAL;
    return -1;
}
int _getpid(void) { return 1; }
bool retail_init_arena(const char *path) {
    hb_shared->prepare_unload = release_blocks;
#ifdef NANO_PAL_PAGES
    uint32_t before_pages = hb_os_heap_free();
    nano_pages_open();
    pages_bytes = before_pages - hb_os_heap_free();
#endif
    if (!setjmp(escape) && retail_boot(path)) {
        load_optional_blocks();
#ifdef NANO_BEACH_TEST
        if (!beach_restore()) { release_blocks(); return false; }
#endif
        return true;
    }
    release_blocks();
    return false;
}
bool retail_next_frame(unsigned keys) {
    if (setjmp(escape)) {
        release_blocks();
        return false;
    }
    slice_budget_us = retail_has_picture() ? NANO_PS1_GAMEPLAY_SLICE_US : 8000u;
    slice_start = hb_time_uptime_us();
#ifdef NANO_BEACH_TEST
    keys = beach_pad();
#endif
    retail_step(keys);
    return true;
}
