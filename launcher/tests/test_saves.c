/* Host test: the core's side (nano_saves.c) and the launcher's side (saves.c) of the holding
 * file, over a folder that stands in for the iPod's disk. Power cuts are writes that stop. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[512];
static const char *at(const char *p) { static char b[2][1200]; static int k; k ^= 1; snprintf(b[k], sizeof b[k], "%s%s", root, p); return b[k]; }
static int pages_left = -1, writes_left = -1;       /* -1: no limit */

/* ---- iPod OS file calls ---- */
#define hb_os_alloc malloc
#define hb_os_free free
static uint32_t hb_fs_size(const char *p) { struct stat s; return stat(at(p), &s) || S_ISDIR(s.st_mode) ? 0 : (uint32_t)s.st_size; }
static bool hb_fs_is_dir(const char *p) { struct stat s; return !stat(at(p), &s) && S_ISDIR(s.st_mode); }
static bool hb_fs_mkdir(const char *p) { return !mkdir(at(p), 0755); }
static bool hb_fs_remove(const char *p) { return !remove(at(p)); }
static uint32_t hb_fs_read(const char *p, void *b, uint32_t n) { FILE *f = fopen(at(p), "rb"); if (!f) return 0; n = (uint32_t)fread(b, 1, n, f); fclose(f); return n; }
#define hb_fs_read_chunked hb_fs_read
static bool hb_fs_write(const char *p, const void *b, uint32_t n)
{
    if (writes_left == 0) return false;
    FILE *f = fopen(at(p), "wb"); if (!f) return false;
    if (writes_left > 0 && --writes_left == 0) { fwrite(b, 1, n / 2, f); fclose(f); return false; }
    fwrite(b, 1, n, f); fclose(f); return true;
}
#define SAVES_HOST_TEST
#define len launcher_len
#include "../saves.c"
#undef len

/* ---- NanoOS file calls ---- */
#include "../../.deps/NanoOS/sdk/include/nano_fs.h"
struct nano_file { FILE *f; uint64_t size; };
static int read_only;
nano_file_t *nano_fs_open(const char *p) { FILE *f = fopen(at(p), "r+b"); if (!f) return 0; nano_file_t *n = malloc(sizeof *n); n->f = f; n->size = hb_fs_size(p); return n; }
uint64_t nano_fs_size(const nano_file_t *f) { return f->size; }
int nano_fs_pread(nano_file_t *f, uint64_t off, void *b, uint32_t n) { fseek(f->f, (long)off, 0); return (int)fread(b, 1, n, f->f); }
void nano_fs_close(nano_file_t *f) { fclose(f->f); free(f); }
int nano_fs_read_only(void) { return read_only; }
int nano_fs_write_page(nano_file_t *f, const uint32_t s[4], const void *d)
{
    if (pages_left == 0) return -1;
    if (pages_left > 0) pages_left--;
    for (int i = 0; i < 4; i++) {
        assert((s[i] + 1u) * 4096u <= f->size);
        for (int j = 0; j < i; j++) assert(s[i] != s[j]);
        fseek(f->f, (long)s[i] * 4096, 0); fwrite((const char *)d + i * 4096, 1, 4096, f->f);
    }
    fflush(f->f);
    return 0;
}
#define page core_page
#include "../../.deps/NanoOS/sdk/src/nano_saves.c"
/* opening Arcade: the game that runs next looks at the holding file afresh */
static int boot(void) { scanned = 0; return saves_export(); }

static uint8_t a[NSV_MAX_BYTES + 1], b[NSV_MAX_BYTES + 1];
static void fill(uint8_t *p, uint32_t n, unsigned seed) { for (uint32_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 7u + seed + (i >> 8)); }
static int holds(const char *p, unsigned seed, uint32_t n) { fill(a, n, seed); return hb_fs_size(p) == n && hb_fs_read(p, b, n) == n && !memcmp(a, b, n); }
static void place(const char *p, unsigned seed, uint32_t n) { fill(a, n, seed); assert(hb_fs_write(p, a, n)); }
static int store(const char *p, unsigned seed, uint32_t n, struct nsv_base *base) { fill(a, n, seed); return nano_saves_store(p, a, n, base); }
static int loads(const char *p, unsigned seed, uint32_t n, struct nsv_base *base) { fill(a, n, seed); return nano_saves_load(p, b, sizeof b, base) == (int)n && !memcmp(a, b, n); }

int main(int argc, char **argv)
{
    assert(argc == 2); snprintf(root, sizeof root, "%s", argv[1]);
    struct nsv_base base;
    const char *g = "/Data/GameBoy/Game.sav", *card = "/Data/PS1/Disc.mcr";
    hb_fs_mkdir("/Data"); hb_fs_mkdir("/Data/GameBoy"); hb_fs_mkdir("/Data/PS1");

    assert(!nano_saves_ready());
    assert(boot() && hb_fs_size(NSV_PATH) == NSV_FILE_BYTES && nano_saves_ready());
    assert(!boot());                                   /* nothing to do: nothing written */

    /* a new save, newer versions, then its own file */
    assert(nano_saves_load(g, b, sizeof b, &base) == 0 && !base.exists);
    for (unsigned i = 1; i <= 40; i++) { assert(!store(g, i, 8192, &base)); assert(loads(g, i, 8192, &base)); }
    assert(boot() && holds(g, 40, 8192));
    assert(loads(g, 40, 8192, &base) && base.exists && base.size == 8192);
    assert(!boot());

    /* full-size card, odd sizes, and the file is updated in place */
    assert(nano_saves_load(card, b, sizeof b, &base) == 0);
    assert(!store(card, 5, 131072, &base) && loads(card, 5, 131072, &base));
    assert(!store("/Data/GameBoy/Tiny.sav", 9, 512, &base) && loads("/Data/GameBoy/Tiny.sav", 9, 512, &base));
    assert(!store("/Data/GameBoy/Max.sav", 3, NSV_MAX_BYTES, &base) && loads("/Data/GameBoy/Max.sav", 3, NSV_MAX_BYTES, &base));
    assert(store("/Data/GameBoy/Big.sav", 3, NSV_MAX_BYTES + 1u, &base));
    assert(boot() && holds(card, 5, 131072) && holds("/Data/GameBoy/Tiny.sav", 9, 512));
    assert(loads(card, 5, 131072, &base)); assert(!store(card, 6, 131072, &base));
    assert(boot() && holds(card, 6, 131072) && !hb_fs_size("/Data/PS1/Disc (Arcade).mcr") && !hb_fs_size(JOB_PATH));

    /* power cut at every point of a save: the version before it stays */
    assert(loads(card, 6, 131072, &base)); assert(!store(card, 7, 131072, &base));
    for (int cut = 0; cut < 9; cut++) { pages_left = cut; assert(store(card, 8, 131072, &base)); pages_left = -1; assert(loads(card, 7, 131072, &base)); }
    assert(!store(card, 8, 131072, &base) && loads(card, 8, 131072, &base));

    /* power cut at every write of the export: the next start finishes it, nothing beside it */
    for (int cut = 1; cut <= 3; cut++) {
        writes_left = cut; boot(); writes_left = -1;
        boot();
        assert(holds(card, 8 + (unsigned)cut - 1, 131072) && nano_saves_ready() && !hb_fs_size("/Data/PS1/Disc (Arcade).mcr"));
        assert(loads(card, 8 + (unsigned)cut - 1, 131072, &base));
        assert(!store(card, 8 + (unsigned)cut, 131072, &base));
    }
    assert(boot() && holds(card, 11, 131072));

    /* the person put another file there: theirs stays, ours goes beside it */
    assert(loads(g, 40, 8192, &base)); assert(!store(g, 41, 8192, &base));
    place(g, 99, 8192);
    assert(boot() && holds(g, 99, 8192) && holds("/Data/GameBoy/Game (Arcade).sav", 41, 8192));
    assert(loads(g, 99, 8192, &base)); assert(!store(g, 42, 8192, &base));
    place(g, 98, 32768);
    assert(boot() && holds(g, 98, 32768) && holds("/Data/GameBoy/Game (Arcade 2).sav", 42, 8192));

    /* the game's folder has gone */
    assert(!store("/Data/Gone/Old.sav", 4, 8192, &base));
    assert(boot() && holds("/Data/Saved games/Old.sav", 4, 8192));

    /* 12 games fill it; an older version or a finished copy frees a slot, never another game's save */
    char p[64];
    memset(&base, 0, sizeof base);
    for (unsigned i = 0; i < NSV_SLOTS; i++) { snprintf(p, sizeof p, "/Data/GameBoy/F%u.sav", i); assert(!store(p, i, 4096, &base)); }
    assert(store("/Data/GameBoy/F0.sav", 77, 4096, &base) == -2);
    for (unsigned i = 0; i < NSV_SLOTS; i++) { snprintf(p, sizeof p, "/Data/GameBoy/F%u.sav", i); assert(loads(p, i, 4096, &base)); }
    assert(boot());
    for (unsigned i = 0; i < NSV_SLOTS; i++) { snprintf(p, sizeof p, "/Data/GameBoy/F%u.sav", i); assert(holds(p, i, 4096)); }
    read_only = 1; assert(!nano_saves_ready() && store(g, 1, 8192, &base)); read_only = 0;
    puts("saves: ok");
    return 0;
}
