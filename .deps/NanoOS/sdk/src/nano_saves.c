#include "nano_saves.h"
#include "nano_fs.h"
#include <string.h>

static uint32_t page[4096] __attribute__((aligned(32)));   /* 16 KiB: one write, or a head while reading */

static nano_file_t *store_open(void) {
    nano_file_t *f = nano_fs_open(NSV_PATH);
    if (f && nano_fs_size(f) != NSV_FILE_BYTES) { nano_fs_close(f); f = 0; }
    return f;
}
static int read_all(nano_file_t *f, uint32_t off, void *buf, uint32_t n) {
    for (uint32_t done = 0; done < n;) {
        int got = nano_fs_pread(f, off + done, (uint8_t *)buf + done, n - done);
        if (got <= 0) return -1;
        done += (uint32_t)got;
    }
    return 0;
}
/* crc of a file's bytes; the first cap of them also go to buf */
static int copy_crc(nano_file_t *f, uint32_t off, uint32_t size, void *buf, uint32_t cap, uint32_t *crc) {
    uint32_t c = 0;
    for (uint32_t done = 0; done < size;) {
        uint32_t n = size - done > sizeof page ? sizeof page : size - done;
        if (read_all(f, off + done, page, n)) return -1;
        c = nsv_crc(c, page, n);
        if (buf && done < cap) memcpy((uint8_t *)buf + done, page, n > cap - done ? cap - done : n);
        done += n;
    }
    *crc = c;
    return 0;
}
static int slot_head(nano_file_t *f, unsigned slot, struct nsv_head *h) {
    return !read_all(f, slot * NSV_SLOT_BYTES, h, sizeof *h) && nsv_head_ok(h);
}
static int slot_good(nano_file_t *f, unsigned slot, const struct nsv_head *h) {
    uint32_t crc;
    return !copy_crc(f, slot * NSV_SLOT_BYTES + 4096u, h->size, 0, 0, &crc) && crc == h->crc;
}
/* What the holding file has. Only this file writes it while a game runs, so one look is enough. */
static struct nsv_head heads[NSV_SLOTS];
static uint8_t live[NSV_SLOTS], scanned;   /* live: a whole save */
static void scan(nano_file_t *f) {
    if (scanned) return;
    for (unsigned s = 0; s < NSV_SLOTS; ++s) live[s] = slot_head(f, s, &heads[s]) && slot_good(f, s, &heads[s]);
    scanned = 1;
}
/* the slot with the newest whole version of path, or -1 */
static int newest(nano_file_t *f, const char *path) {
    int best = -1;
    scan(f);
    for (int s = 0; s < (int)NSV_SLOTS; ++s)
        if (live[s] && !strcmp(heads[s].path, path) && (best < 0 || heads[s].seq > heads[best].seq)) best = s;
    return best;
}

int nano_saves_ready(void) {
    if (nano_fs_read_only()) return 0;
    nano_file_t *f = store_open();
    if (f) nano_fs_close(f);
    return f != 0;
}

int nano_saves_load(const char *path, void *buf, uint32_t cap, struct nsv_base *base) {
    memset(base, 0, sizeof *base);
    if (strlen(path) >= NSV_PATH_MAX) return -1;
    nano_file_t *f = store_open();
    if (f) {
        uint32_t crc;
        int s = newest(f, path), rc = 0;
        if (s >= 0) {
            const struct nsv_head *h = &heads[s];
            rc = copy_crc(f, (uint32_t)s * NSV_SLOT_BYTES + 4096u, h->size, buf, cap, &crc) || crc != h->crc ? -1 : (int)h->size;
            *base = h->base;
        }
        nano_fs_close(f);
        if (rc) return rc;
    }
    f = nano_fs_open(path);
    if (!f) return 0;
    uint64_t size = nano_fs_size(f);
    int rc = size > 0x100000u ? -1 : (int)size;
    if (rc > 0 && copy_crc(f, 0, (uint32_t)size, buf, cap, &base->crc)) rc = -1;
    if (rc >= 0) { base->exists = 1; base->size = (uint32_t)size; }
    nano_fs_close(f);
    return rc;
}

int nano_saves_store(const char *path, const void *data, uint32_t size, const struct nsv_base *base) {
    if (!size || size > NSV_MAX_BYTES || path[0] != '/' || strlen(path) >= NSV_PATH_MAX || nano_fs_read_only()) return -1;
    nano_file_t *f = store_open();
    if (!f) return -1;
    /* a free slot: no head, a torn save, or one with a newer version elsewhere */
    uint32_t seq = 0;
    int target = -1;
    scan(f);
    for (unsigned s = 0; s < NSV_SLOTS; ++s) if (live[s] && heads[s].seq > seq) seq = heads[s].seq;
    for (int s = 0; s < (int)NSV_SLOTS && target < 0; ++s)
        if (!live[s] || newest(f, heads[s].path) != s) target = s;
    if (target < 0 || seq == 0xffffffffu) { nano_fs_close(f); return -2; }   /* full until Arcade is next opened */

    struct nsv_head n;
    memset(&n, 0, sizeof n);
    n.magic = NSV_MAGIC; n.seq = seq + 1u; n.size = size; n.crc = nsv_crc(0, data, size); n.base = *base;
    memcpy(n.path, path, strlen(path));
    n.head_crc = nsv_head_crc(&n);

    /* data sectors in order, blanks up to a multiple of four, the head as the very last sector */
    live[target] = 0;
    uint32_t first = (uint32_t)target * (NSV_SLOT_BYTES / 4096u), pages = ((size + 4095u) / 4096u + 1u + 3u) / 4u;
    int rc = 0;
    for (uint32_t p = 0; p < pages && !rc; ++p) {
        uint32_t sector[4];
        memset(page, 0, sizeof page);
        for (uint32_t i = 0; i < 4; ++i) {
            uint32_t k = p * 4u + i, off = k * 4096u;
            sector[i] = first + 1u + k;
            if (p == pages - 1u && i == 3u) { sector[i] = first; memcpy(page + 3072, &n, sizeof n); }
            else if (off < size) memcpy(page + i * 1024u, (const uint8_t *)data + off, size - off > 4096u ? 4096u : size - off);
        }
        rc = nano_fs_write_page(f, sector, page);
    }
    nano_fs_close(f);
    if (!rc) { heads[target] = n; live[target] = 1; }
    return rc;
}
