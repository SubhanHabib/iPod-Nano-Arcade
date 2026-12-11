#include "runtime.h"
#include "hb_sdk.h"
#include "hb_heap.h"
#include "hb_reloc.h"
#include <lrc_hash.h>
#include <string.h>

extern const char *nano_library_disc(const char *);
extern bool nano_is_pal_harry_disc(void);
struct expected_page { uint16_t page, bytes; uint8_t sha[32]; };
static const struct expected_page pages[] = {
#include NANO_PAL_PAGES
};
/* The original game streams data into some code addresses. A generated page
   checks each executed word against live RAM before using its native operation. */
enum { NSLOTS = 250, PAGE_COUNT = 2048 };
struct cache_slot { unsigned page, use; void *arena; nano_page_fn fn; };
static struct page_cache {
    struct cache_slot slots[NSLOTS];
    uint8_t indices[PAGE_COUNT], missing[PAGE_COUNT], input[8192];
} *cache;
#define slots (cache->slots)
#define which (cache->indices)
#define absent (cache->missing)
#define scratch (cache->input)
static unsigned age;
int nano_pages_active;
unsigned nano_pages_hits, nano_pages_fallback, nano_pages_loads;

void nano_pages_open(void) {
    if (!nano_is_pal_harry_disc()) return;
    /* The first page address varies by title. Only arm the backend if its
       first signed-in-build page exists in this selected game's directory. */
    char first[] = "aot/0000.arm";
    const char hex[] = "0123456789abcdef";
    for (unsigned i=0;i<4;i++) first[7-i]=hex[(pages[0].page>>(4*i))&15];
    const char *path = nano_library_disc(first);
    if (hb_fs_size(path) != pages[0].bytes) return;
    cache = hb_os_alloc(sizeof(*cache));
    if (cache) { memset(cache, 0, sizeof(*cache)); nano_pages_active = 1; }
}
void nano_pages_close(void) {
    nano_pages_active = 0;
    if (cache) {
        for (unsigned i = 0; i < NSLOTS; i++)
            if (slots[i].arena) hb_os_free(slots[i].arena);
        hb_os_free(cache);
        cache = 0;
    }
    age = nano_pages_hits = nano_pages_fallback = nano_pages_loads = 0;
}
nano_page_fn nano_page_at(unsigned page) {
    if (page >= PAGE_COUNT || absent[page]) return 0;
    if (which[page]) {
        struct cache_slot *slot = &slots[which[page]-1];
        slot->use = ++age;
        return slot->fn;
    }
    unsigned lo = 0, hi = sizeof(pages)/sizeof(pages[0]);
    while (lo < hi) {
        unsigned mid = (lo + hi)/2;
        if (pages[mid].page < page) lo = mid+1; else hi = mid;
    }
    if (lo == sizeof(pages)/sizeof(pages[0]) || pages[lo].page != page) {
        absent[page]=1;
        return 0;
    }
    unsigned bytes = pages[lo].bytes;
    char name[] = "aot/0000.arm";
    const char hex[] = "0123456789abcdef";
    for (unsigned i=0;i<4;i++) name[7-i]=hex[(page>>(4*i))&15];
    const char *path = nano_library_disc(name);
    if (bytes > sizeof(scratch) || hb_fs_size(path)!=bytes || hb_fs_read_chunked(path,scratch,bytes)!=bytes) {
        absent[page]=1;
        return 0;
    }
    struct sha256_state state;
    uint8_t sha[32];
    sha256_stream_init(&state,0); sha256_stream_update(&state,scratch,bytes); sha256_stream_final(&state,sha);
    if (memcmp(pages[lo].sha,sha,sizeof(sha))) { absent[page]=1; return 0; }
    unsigned n=NSLOTS;
    int evict = hb_os_heap_free() < bytes + 65536u || hb_os_heap_largest() < bytes + 64u;
    for (unsigned i=0; i<NSLOTS; ++i) {
        if (slots[i].arena && nano_page_in_use(slots[i].page)) continue;
        if (!evict && !slots[i].arena) { n=i; break; }
        if (slots[i].arena && (n==NSLOTS || slots[i].use < slots[n].use)) n=i;
    }
    if (n==NSLOTS) return 0;
    struct cache_slot *slot=&slots[n];
    if (slot->arena) { which[slot->page]=0; hb_os_free(slot->arena); }
    slot->fn=(nano_page_fn)hb_reloc_load(scratch,hb_os_alloc,&slot->arena);
    if (!slot->fn) {slot->use=0; return 0;}
    slot->page=page; slot->use=++age; which[page]=n+1; ++nano_pages_loads;
    return slot->fn;
}
