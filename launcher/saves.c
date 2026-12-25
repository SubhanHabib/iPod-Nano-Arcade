/* Copies the saves that the games left in the holding file (nano_saves.h) to their ordinary
 * files, with the iPod OS's own file calls, before Arcade starts; also makes the holding file.
 *
 * Nothing is dropped from the holding file until every save in it has been written and read
 * back. A file that someone put in place of the one the game loaded wins: it stays, and the
 * save from Arcade goes beside it as "Game (Arcade).sav". */
#include "saves.h"
#include "../.deps/NanoOS/sdk/include/nano_saves.h"

#ifndef SAVES_HOST_TEST
#include "hb_sdk.h"
#include "hb_heap.h"
#endif

#define JOB_PATH  "/Data/ArcadeSaves.job"   /* the head of the save being written over an older file */
#define LOST_DIR  "/Data/Saved games"       /* for saves whose game folder has gone */

static uint32_t len(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static int same(const void *a, const void *b, uint32_t n)
{
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    while (n--) if (*x++ != *y++) return 0;
    return 1;
}
static int put(char *out, uint32_t cap, uint32_t at, const char *s, uint32_t n)
{
    if (at + n >= cap) return 0;
    for (uint32_t i = 0; i < n; i++) out[at + i] = s[i];
    out[at + n] = 0;
    return 1;
}
static uint32_t slash_at(const char *path)
{
    uint32_t at = 0;
    for (uint32_t i = 0; path[i]; i++) if (path[i] == '/') at = i;
    return at;
}

/* Writes and reads back; check has room for size bytes. */
static int write_checked(const char *path, const void *data, uint32_t size, uint8_t *check)
{
    return hb_fs_write(path, data, size) && hb_fs_size(path) == size &&
           hb_fs_read(path, check, size) == size && same(check, data, size);
}

/* "Game.sav" to "Game (Arcade).sav", "Game (Arcade 2).sav"...: the first name that is free or
 * already holds this save. */
static int write_beside(const char *path, const void *data, uint32_t size, uint8_t *check)
{
    char name[NSV_PATH_MAX + 16];
    uint32_t n = len(path), dot = n, dir = slash_at(path);
    for (uint32_t i = dir + 1; i < n; i++) if (path[i] == '.') dot = i;
    for (uint32_t k = 1; k <= 99; k++) {
        char tag[16] = " (Arcade";
        uint32_t t = 8;
        if (k > 1) { tag[t++] = ' '; if (k > 9) tag[t++] = (char)('0' + k / 10); tag[t++] = (char)('0' + k % 10); }
        tag[t++] = ')';
        if (!put(name, sizeof name, 0, path, dot) || !put(name, sizeof name, dot, tag, t) ||
            !put(name, sizeof name, dot + t, path + dot, n - dot)) return 0;
        uint32_t have = hb_fs_size(name);
        if (!have) return write_checked(name, data, size, check);
        if (have == size && hb_fs_read(name, check, size) == size && same(check, data, size)) return 1;
    }
    return 0;
}

static int export_one(const struct nsv_head *h, const uint8_t *data, uint8_t *check)
{
    char dir[NSV_PATH_MAX], lost[NSV_PATH_MAX + 32];
    const char *path = h->path;
    uint32_t cut = slash_at(path);
    put(dir, sizeof dir, 0, path, cut);
    if (cut && !hb_fs_is_dir(dir)) {
        if (!hb_fs_is_dir(LOST_DIR)) hb_fs_mkdir(LOST_DIR);
        if (!put(lost, sizeof lost, 0, LOST_DIR, len(LOST_DIR)) ||
            !put(lost, sizeof lost, len(LOST_DIR), path + cut, len(path) - cut)) return 0;
        uint32_t have = hb_fs_size(lost);
        return have ? write_beside(lost, data, h->size, check) : write_checked(lost, data, h->size, check);
    }

    uint32_t have = hb_fs_size(path);
    if (!have) return write_checked(path, data, h->size, check);   /* new, or an interrupted write */
    int ours = 0;
    if (have <= NSV_MAX_BYTES) {
        if (hb_fs_read(path, check, have) != have) return 0;
        uint32_t crc = nsv_crc(0, check, have);
        if (have == h->size && crc == h->crc) return 1;
        ours = h->base.exists && h->base.size == have && h->base.crc == crc;
    }
    if (!ours) {   /* cut off while writing this very save? */
        static struct nsv_head job;
        ours = hb_fs_size(JOB_PATH) == sizeof job && hb_fs_read(JOB_PATH, &job, sizeof job) == sizeof job && same(&job, h, sizeof job);
    }
    if (!ours) return write_beside(path, data, h->size, check);
    if (!write_checked(JOB_PATH, h, sizeof *h, check)) return 0;
    if (!write_checked(path, data, h->size, check)) return 0;
    hb_fs_remove(JOB_PATH);
    return 1;
}

int saves_export(void)
{
    uint32_t have = hb_fs_size(NSV_PATH);
    uint8_t *store = (uint8_t *)hb_os_alloc(NSV_FILE_BYTES), *check = (uint8_t *)hb_os_alloc(NSV_MAX_BYTES);
    int wrote = 0, kept = 0, held = 0;
    if (!store || !check) goto out;
    if (have == NSV_FILE_BYTES) {
        if (hb_fs_read_chunked(NSV_PATH, store, NSV_FILE_BYTES) != NSV_FILE_BYTES) goto out;
        for (uint32_t s = 0; s < NSV_SLOTS; s++) {
            const struct nsv_head *h = (const struct nsv_head *)(store + s * NSV_SLOT_BYTES);
            const uint8_t *data = (const uint8_t *)h + 4096u;
            if (!nsv_head_ok(h) || nsv_crc(0, data, h->size) != h->crc) continue;
            held = 1;
            int newest = 1;
            for (uint32_t o = 0; o < NSV_SLOTS && newest; o++) {
                const struct nsv_head *g = (const struct nsv_head *)(store + o * NSV_SLOT_BYTES);
                if (o != s && nsv_head_ok(g) && g->seq > h->seq && same(g->path, h->path, len(h->path) + 1u) &&
                    nsv_crc(0, (const uint8_t *)g + 4096u, g->size) == g->crc) newest = 0;
            }
            if (!newest) continue;
            if (export_one(h, data, check)) wrote = 1; else kept = 1;
        }
        if (kept || !held) goto out;                 /* nothing to clear, or try again next time */
    }
    /* missing, a wrong size, or every save is now in its own file: an empty one */
    for (uint32_t i = 0; i < NSV_FILE_BYTES / 4u; i++) ((uint32_t *)store)[i] = 0;
    if (!hb_fs_is_dir("/Data")) hb_fs_mkdir("/Data");
    if (hb_fs_write(NSV_PATH, store, NSV_FILE_BYTES)) wrote = 1;
out:
    if (check) hb_os_free(check);
    if (store) hb_os_free(store);
    return wrote;
}
