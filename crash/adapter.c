#include "common.h"
#include "globals.h"
#include "gool.h"
#include "ns.h"
#include <setjmp.h>

extern void *hb_os_alloc(unsigned);
extern void hb_os_free(void *);
extern unsigned hb_fs_size(const char *);
extern unsigned hb_fs_read_chunked(const char *, void *, unsigned);
extern void C1Begin(int), C1Step(void), crash_video_init(void);
extern volatile unsigned crash_native_pad;
extern gool_object *crash;
extern lid_t cur_lid;
extern uint32_t cur_progress;
static jmp_buf recovery;
static struct allocation {
    struct allocation *next, *prev;
    size_t bytes, pad;
} *head;
unsigned crash_error, heap_used, peak_heap, c1_ticks;
int observation[12];

void crash_fail(void) {
    if (!crash_error)
        crash_error = 1;
    longjmp(recovery, 1);
}
void *crash_malloc(size_t n) {
    if (n > (16u << 20))
        crash_fail();
    struct allocation *a = hb_os_alloc(sizeof(*a) + n);
    if (!a) {
        crash_error = 2;
        crash_fail();
    }
    a->prev = 0;
    a->next = head;
    a->bytes = n;
    if (head)
        head->prev = a;
    head = a;
    heap_used += n;
    if (heap_used > peak_heap)
        peak_heap = heap_used;
    return a + 1;
}
void crash_free(void *p) {
    if (!p)
        return;
    struct allocation *a = (struct allocation *)p - 1;
    if (a->prev)
        a->prev->next = a->next;
    else
        head = a->next;
    if (a->next)
        a->next->prev = a->prev;
    heap_used -= a->bytes;
    hb_os_free(a);
}
void *crash_calloc(size_t n, size_t s) {
    if (n && s > SIZE_MAX / n)
        crash_fail();
    return memset(crash_malloc(n * s), 0, n * s);
}
void *crash_realloc(void *p, size_t n) {
    if (!p)
        return crash_malloc(n);
    if (!n) {
        crash_free(p);
        return NULL;
    }
    struct allocation *a = (struct allocation *)p - 1;
    if (a->bytes >= n)
        return p;
    void *q = crash_malloc(n);
    memcpy(q, p, a->bytes);
    crash_free(p);
    return q;
}
static void *read_asset(char *path, unsigned exact) {
    unsigned n = hb_fs_size(path);
    if (!n || (exact && n != exact) || n > (256u << 10)) {
        crash_error = 3;
        crash_fail();
    }
    void *p = crash_malloc(n);
    if (hb_fs_read_chunked(path, p, n) != n) {
        crash_error = 4;
        crash_fail();
    }
    return p;
}
uint8_t *NSFileReadRange(char *name, int start, int end, size_t *size) {
    char path[64];
    (void)name;
    if (start || end != -1)
        crash_fail();
    sprintf(path, "/Data/Crash/%02x/nsd", cur_lid);
    if (size)
        *size = hb_fs_size(path);
    return read_asset(path, 0);
}
page *nano_load_page(int lid, int idx) {
    char path[64];
    sprintf(path, "/Data/Crash/%02x/%02x", lid, idx);
    return read_asset(path, 65536);
}
int nano_begin(void) {
    if (setjmp(recovery))
        return 0;
    crash_video_init();
    C1Begin(LID_TITLE);
    return 1;
}
int nano_step(unsigned keys) {
    if (setjmp(recovery))
        return 0;
    crash_native_pad = keys;
    C1Step();
    ++c1_ticks;
    observation[0] = cur_lid;
    observation[1] = !!crash;
    if (crash) {
        observation[2] = crash->process.vectors.trans.x;
        observation[3] = crash->process.vectors.trans.y;
        observation[4] = crash->process.vectors.trans.z;
    }
    observation[5] = death_count;
    observation[6] = box_count;
    observation[7] = game_state;
    observation[8] = cur_map_level;
    observation[9] = cur_progress;
    observation[10] = heap_used;
    observation[11] = peak_heap;
    return 1;
}
int nano_close(void) {
    while (head)
        crash_free(head + 1);
    return 1;
}
int *__errno(void) {
    static int e;
    return &e;
}
/* Newlib's formatting internals may request a small reentrant heap. */
void *_sbrk(int n) {
    static union {
        long long align;
        char bytes[8192];
    } scratch;
    static int used;
    if (n < -used || n > (int)sizeof(scratch.bytes) - used)
        return (void *)-1;
    char *p = scratch.bytes + used;
    used += n;
    return p;
}
void _exit(int status) {
    (void)status;
    crash_fail();
    __builtin_unreachable();
}
