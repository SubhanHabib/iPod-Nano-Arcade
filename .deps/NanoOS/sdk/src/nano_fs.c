#include "nano_fs.h"
#include "nano_app.h"
#include "memmap.h"
#include "storage/nano_game.h"
#include <stdlib.h>
#include <string.h>

/* ns_game (~1.6 MiB) at the bottom of MM_GAME_HEAP (nano_heap.h NANO_FS_STATE_*): the rest of
 * the window, up to 0x0b000000, is one heap region. It used to sit at +0x00400000, splitting the
 * window into 4 MiB and 10 MiB regions, so no allocation could exceed 10 MiB (Clash of Clans'
 * guest memory ran out in battles). The kernel's mount handoff (handoff.h, 0x0a5c0000) lies in
 * that heap region now: nano_fs_mount reads it before an app allocates anything big. */
#include "nano_heap_layout.h"
static struct ns_game *const g_ns_game = (struct ns_game *)(uintptr_t)NANO_FS_STATE_ADDR;
#include "handoff.h"
_Static_assert(sizeof(struct ns_game) <= NANO_FS_STATE_BYTES, "ns_game outgrew its reserved space (nano_heap_layout.h)");
_Static_assert(NANO_FS_STATE_ADDR + NANO_FS_STATE_BYTES <= NS_HANDOFF_ADDR, "ns_game overlaps the kernel volume handoff window");
static int g_mounted = 0;

struct nano_file {
    struct ns_file file;
    uint64_t pos;
#ifdef NANO_EMU_FILES_ADDR
    const uint8_t *emu;
#endif
};

#ifdef NANO_EMU_FILES_ADDR
/* Emulator-only file source (NanoEmu has no iPod disk). The host stages a table in RAM:
 *   u32 "NEMU", count, log_off, log_cap; count x { char path[120]; u32 off; u32 size }
 * (offsets from the table start; paths are full HFS+ paths). Every open is appended to
 * the log at log_off as "+path\n" (found) or "-path\n" (missing), so the host can stage
 * exactly the files a game reads. Files are served from RAM; nothing touches NAND. */
#include <string.h>
struct nemu_entry { char path[120]; uint32_t off, size; };
static const uint32_t *nemu(void) {
    const uint32_t *t = (const uint32_t *)(uintptr_t)(NANO_EMU_FILES_ADDR);
    return t[0] == 0x554d454eu ? t : 0;
}
static void nemu_log(const uint32_t *t, char mark, const char *path) {
    uint32_t *used = (uint32_t *)(uintptr_t)((uintptr_t)t + t[2]);
    char *log = (char *)(used + 1);
    uint32_t n = (uint32_t)strlen(path);
    if (*used + n + 2 > t[3] - 4u) return;
    log[(*used)++] = mark;
    memcpy(log + *used, path, n); *used += n;
    log[(*used)++] = '\n';
}
#endif

int nano_fs_mount(void) {
    if (g_mounted) return 0;
#ifdef NANO_EMU_FILES_ADDR
    if (nemu()) { g_mounted = 1; return 0; }
#endif
    const struct nanoos_api *api = nano_app_api();
    if (!api) return -1;
    int rc = ns_nano_game_mount(g_ns_game, api);
    if (rc == 0) g_mounted = 1;
    return rc;
}

nano_file_t *nano_fs_open(const char *path) {
    if (!path || !g_mounted) return 0;
    nano_file_t *f = (nano_file_t *)calloc(1, sizeof(nano_file_t));
    if (!f) return 0;
#ifdef NANO_EMU_FILES_ADDR
    const uint32_t *t = nemu();
    if (t) {
        const struct nemu_entry *e = (const struct nemu_entry *)(t + 4);
        for (uint32_t i = 0; i < t[1]; ++i, ++e) {
            if (strncmp(e->path, path, sizeof e->path) == 0) {
               
                f->file.fork.size = e->size;
                f->emu = (const uint8_t *)t + e->off;
                nemu_log(t, '+', path);
                return f;
            }
        }
        nemu_log(t, '-', path);
        free(f);
        return 0;
    }
#endif
    if (ns_game_open(g_ns_game, path, &f->file) != 0) {
        free(f);
        return 0;
    }
    f->pos = 0;
    return f;
}

struct list_ctx { int (*each)(void *, const char *, int); void *arg; };
static int list_one(void *a, const char *name, uint32_t kind) {
    struct list_ctx *c = (struct list_ctx *)a;
    return c->each(c->arg, name, kind == 1);
}
int nano_fs_list(const char *dir, int (*each)(void *arg, const char *name, int is_dir), void *arg) {
    if (!dir || !each || !g_mounted) return -1;
#ifdef NANO_EMU_FILES_ADDR
    const uint32_t *t = nemu();
    if (t) {
        size_t n = strlen(dir);
        while (n && dir[n - 1] == '/') --n;
        const struct nemu_entry *e = (const struct nemu_entry *)(t + 4);
        int any = 0;
        for (uint32_t i = 0; i < t[1]; ++i, ++e) {
            if (strncmp(e->path, dir, n) || e->path[n] != '/') continue;
            const char *rest = e->path + n + 1, *slash = strchr(rest, '/');
            char name[120]; size_t k = slash ? (size_t)(slash - rest) : strlen(rest);
            if (!k || k >= sizeof name) continue;
            memcpy(name, rest, k); name[k] = 0; any = 1;
            if (each(arg, name, slash != 0)) break;
        }
        return any ? 0 : -1;
    }
#endif
    struct list_ctx c = { each, arg };
    return ns_game_list(g_ns_game, dir, list_one, &c) ? -1 : 0;
}

uint64_t nano_fs_size(const nano_file_t *f) {
    return f ? f->file.fork.size : 0u;
}

int nano_fs_pread(nano_file_t *f, uint64_t off, void *buf, uint32_t len) {
    if (!f || !buf || !len || !g_mounted) return -1;
    if (off >= f->file.fork.size) return 0;
    uint64_t avail = f->file.fork.size - off;
    uint32_t want = (uint64_t)len > avail ? (uint32_t)avail : len;
    uint32_t got = 0;
#ifdef NANO_EMU_FILES_ADDR
    if (f->emu) { memcpy(buf, f->emu + off, want); return (int)want; }
#endif
    if (ns_game_read(g_ns_game, &f->file, off, buf, want, &got) != 0) return -1;
    return (int)got;
}

int nano_fs_read(nano_file_t *f, void *buf, uint32_t len) {
    int got = nano_fs_pread(f, f->pos, buf, len);
    if (got > 0) f->pos += (uint32_t)got;
    return got;
}

int nano_fs_seek(nano_file_t *f, int64_t offset, int whence) {
    if (!f) return -1;
    int64_t base = 0;
    if (whence == 0) base = 0;
    else if (whence == 1) base = (int64_t)f->pos;
    else if (whence == 2) base = (int64_t)f->file.fork.size;
    else return -1;
    int64_t next = base + offset;
    if (next < 0) next = 0;
    if ((uint64_t)next > f->file.fork.size) next = (int64_t)f->file.fork.size;
    f->pos = (uint64_t)next;
    return 0;
}

uint64_t nano_fs_tell(const nano_file_t *f) {
    return f ? f->pos : 0u;
}

void nano_fs_close(nano_file_t *f) {
    free(f);
}

void *nano_fs_read_all(const char *path, uint32_t *out_size) {
    if (out_size) *out_size = 0;
    nano_file_t *f = nano_fs_open(path);
    if (!f) return 0;
    uint64_t sz64 = nano_fs_size(f);
    if (sz64 > 0x01000000u) { nano_fs_close(f); return 0; }
    uint32_t sz = (uint32_t)sz64;
    uint8_t *buf = (uint8_t *)malloc(sz + 1u);
    if (!buf) { nano_fs_close(f); return 0; }
    uint32_t off = 0;
    while (off < sz) {
        int r = nano_fs_read(f, buf + off, sz - off);
        if (r <= 0) break;
        off += (uint32_t)r;
    }
    nano_fs_close(f);
    if (off != sz) { free(buf); return 0; }
    buf[sz] = 0;
    if (out_size) *out_size = sz;
    return buf;
}

/* Save file (nano_fs.h). One open save per game; store needs an open first. */
static int g_save_open, g_save_empty;
int nano_fs_save_open(const char *path, uint32_t game_id, uint32_t schema) {
    g_save_open = g_save_empty = 0;
    if (!path || !game_id || !g_mounted) return -1;
#ifdef NANO_EMU_FILES_ADDR
    if (nemu()) return -1;   /* emulator file table is read-only */
#endif
    int rc = ns_game_save_open(g_ns_game, path, game_id, schema);
    if (rc != 0 && rc != NS_SAVE_EMPTY) return rc < 0 ? rc : -1;
    g_save_open = 1; g_save_empty = rc == NS_SAVE_EMPTY;
    return g_save_empty;
}
int nano_fs_save_load(void *buf, uint32_t cap, uint32_t *len) {
    if (!g_save_open || g_save_empty || !buf || !len) return -1;
    int rc = ns_game_save_load(g_ns_game, buf, cap, len);
    return rc ? (rc < 0 ? rc : -1) : 0;
}
int nano_fs_save_store(const void *buf, uint32_t len) {
    if (!g_save_open || (!buf && len) || len > NANO_FS_SAVE_MAX) return -1;
    int rc = ns_game_save_store(g_ns_game, buf, len);
    if (rc) { g_save_open = 0; return rc < 0 ? rc : -1; }   /* save.h: a failed store needs a fresh mount */
    g_save_empty = 0;
    return 0;
}

/* Overwrite four whole 4 KiB sectors of an existing file in one step (nano_fs.h). */
int nano_fs_write_page(nano_file_t *f, const uint32_t sector[4], const void *data16k) {
    if (!f || !sector || !data16k || !g_mounted) return -1;
    for (unsigned i = 0; i < 4; ++i) {
        if (((uint64_t)sector[i] + 1u) * 4096u > f->file.fork.size) return -1;
        for (unsigned j = 0; j < i; ++j) if (sector[i] == sector[j]) return -1;
    }
#ifdef NANO_EMU_FILES_ADDR
    if (f->emu) {   /* NanoEmu: into the RAM table */
        for (unsigned i = 0; i < 4; ++i)
            memcpy((uint8_t *)(uintptr_t)f->emu + sector[i] * 4096u, (const uint8_t *)data16k + i * 4096u, 4096u);
        return 0;
    }
#endif
    int rc = ns_game_write_page(g_ns_game, &f->file, sector, data16k);
    return rc ? (rc < 0 ? rc : -1) : 0;
}

/* Mount diagnostics for reports: strict rc, stage, detail, sectors, reads, errors, partition
 * prefix (sectors), partition rc, context block, roots, replay pages, mount us. */
void nano_fs_record(uint32_t out[16]) {
    const struct ns_game *g = g_ns_game;
    for (unsigned i = 0; i < 16; ++i) out[i] = g->mount.record[i];
}
/* 1 when the volume mounted read-only (a recovered or reused-block mount): saves fail. */
int nano_fs_read_only(void) {
#ifdef NANO_EMU_FILES_ADDR
    if (nemu()) return 0;
#endif
    return g_mounted && g_ns_game->mount.map.read_only ? 1 : 0;
}
void nano_fs_diag(uint32_t out[12]) {
    const struct ns_game *g = g_ns_game;
    out[0] = (uint32_t)g->strict_mount_rc; out[1] = g->mount.stage; out[2] = g->mount.detail;
    out[3] = g->mount.map.sectors; out[4] = g->mount.reads; out[5] = g->mount.errors;
    out[6] = g->part_prefix; out[7] = (uint32_t)g->part_rc; out[8] = g->mount.context_block;
    out[9] = g->mount.roots; out[10] = g->mount.replay_pages; out[11] = g->mount_us;
}
void nano_fs_lasterr(uint32_t out[8]) {
    const struct ns_disk *d = &g_ns_game->disk;
    out[0] = (uint32_t)d->last_rc; out[1] = d->last_lba; out[2] = d->last_vba; out[3] = d->fails;
    for (unsigned i = 0; i < 4; ++i) out[4 + i] = d->last_rec[i];
}
void nano_fs_more(uint32_t out[12]) {
    const struct ns_mount *m = &g_ns_game->mount;
    out[0] = m->roots | m->root_index << 8 | m->root << 16; out[1] = m->cp_sectors | m->tree_nodes << 16;
    out[2] = m->map.sectors; out[3] = m->map.nruns; out[4] = m->map.nupdates;
    out[5] = m->root_fail_rc; out[6] = m->root_fail_detail;
    out[7] = m->candidate[0].gen; out[8] = m->candidate[0].key;
    out[9] = m->map.checkpoint_generation; out[10] = m->map.checkpoint_key; out[11] = m->replay_pages;
}
void nano_fs_root(uint32_t out[4]) {
    const struct ns_game *g = g_ns_game;
    out[0] = g->mount.candidate[0].block; out[1] = g->mount.candidate[0].gen;
    out[2] = g->mount.candidate[0].key; out[3] = g->mask[g->mount.candidate[0].block % 2088u];
}

/* Readable report of a failed mount, '\n'-separated lines (for a photo of the screen). */
static char *pf_s(char *p, char *e, const char *s) { while (*s && p < e) *p++ = *s++; return p; }
static char *pf_u(char *p, char *e, uint32_t v) {
    char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n && p < e) *p++ = t[--n];
    return p;
}
static char *pf_i(char *p, char *e, int32_t v) {
    if (v < 0) { p = pf_s(p, e, "-"); return pf_u(p, e, (uint32_t)(-(v + 1)) + 1u); }
    return pf_u(p, e, (uint32_t)v);
}
static char *pf_x(char *p, char *e, uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0 && p < e; --i) *p++ = "0123456789ABCDEF"[(v >> (i * 4)) & 15u];
    return p;
}
static uint32_t pf_be(const unsigned char *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }
static uint32_t pf_le(const unsigned char *b) { return (uint32_t)b[3] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[1] << 8 | b[0]; }
int nano_fs_probe_text(char *out, unsigned cap) {
    if (!out || cap < 2) return 0;
    char *p = out, *e = out + cap - 1;
    const struct ns_game *g = g_ns_game;
    const struct ns_mount *m = &g->mount;
    const struct ns_probe *q = &ns_probe;
    p = pf_s(p, e, "rc "); p = pf_i(p, e, g->strict_mount_rc);
    p = pf_s(p, e, " st "); p = pf_u(p, e, m->stage);
    p = pf_s(p, e, " d "); p = pf_x(p, e, m->detail, 8);
    p = pf_s(p, e, " p "); p = pf_i(p, e, g->part_rc);
    if (g->disk.map) {   /* the chip opened: what is on the disk */
        unsigned char b[512];
        p = pf_s(p, e, "\nfs "); p = pf_i(p, e, g->fs_rc); p = pf_s(p, e, g->fs.fat ? " fat " : " hfs ");
        p = pf_u(p, e, g->fs.block_size); p = pf_s(p, e, " at "); p = pf_x(p, e, g->part_prefix, 5);
        p = pf_s(p, e, "+"); p = pf_x(p, e, g->volume_sector ? g->volume_sector - g->part_prefix : 0, 5);
        int rc = ns_game_peek(g_ns_game, g->part_prefix, 0, b, 512);
        if (rc) { p = pf_s(p, e, "\nboot rc "); p = pf_i(p, e, rc); }
        else {
            p = pf_s(p, e, "\nboot "); p = pf_x(p, e, pf_be(b), 8); p = pf_x(p, e, pf_be(b + 4), 8);
            p = pf_s(p, e, " "); p = pf_x(p, e, pf_be(b + 508) & 0xffffu, 4);
            for (unsigned i = 0; i < 4; ++i) {
                const unsigned char *q4 = b + 446 + i * 16;
                if (!q4[4]) continue;
                uint32_t first = pf_le(q4 + 8); unsigned char v[12]; int seen = 0;
                p = pf_s(p, e, "\npt "); p = pf_x(p, e, q4[4], 2); p = pf_s(p, e, " "); p = pf_x(p, e, first, 8);
                p = pf_s(p, e, " "); p = pf_x(p, e, pf_le(q4 + 12), 8);
                /* the partition's first bytes, counting in 4096- then 512-byte sectors */
                for (unsigned u = 0; u < 2 && !seen; ++u) {
                    uint32_t lba = u ? first >> 3 : first, at = u ? (first & 7u) * 512u : 0;
                    if (first > 0x00ffffffu || ns_game_peek(g_ns_game, g->part_prefix + lba, at + 3, v, 12)) continue;
                    p = pf_s(p, e, u ? "\n512 " : "\n4k ");
                    for (unsigned k = 0; k < 10; ++k) p = pf_x(p, e, v[k], 2);
                }
            }
        }
    }
    if (m->root_fail_rc) { p = pf_s(p, e, "\nroot "); p = pf_i(p, e, (int32_t)m->root_fail_rc); p = pf_s(p, e, " "); p = pf_x(p, e, m->root_fail_detail, 8); }
    if (q->active) {
        p = pf_s(p, e, "\nblk "); p = pf_u(p, e, q->blocks_seen);
        p = pf_s(p, e, " rd "); p = pf_u(p, e, q->reads);
        p = pf_s(p, e, " re "); p = pf_u(p, e, q->retried);
        if (q->pick_block) { p = pf_s(p, e, " ok "); p = pf_u(p, e, q->pick_block); p = pf_s(p, e, "/"); p = pf_u(p, e, q->pick_last); }
        for (unsigned i = 0; i < q->blocks_seen && i < NS_PROBE_MAX; ++i) {
            p = pf_s(p, e, "\n"); p = pf_u(p, e, q->b[i].block);
            p = pf_s(p, e, "w"); p = pf_u(p, e, q->b[i].written);
            p = pf_s(p, e, " "); p = pf_x(p, e, q->b[i].tag0, 8);
        }
        if (q->log[0]) { p = pf_s(p, e, "\n"); p = pf_s(p, e, q->log); }
        if (q->fail_why) {
            p = pf_s(p, e, "\nbad pg "); p = pf_u(p, e, q->fail_page);
            p = pf_s(p, e, " why "); p = pf_u(p, e, q->fail_why);
            p = pf_s(p, e, " "); p = pf_x(p, e, q->fail_word, 8);
        }
        p = pf_s(p, e, "\nmask "); p = pf_u(p, e, q->mask_diff);
        p = pf_s(p, e, " odd "); p = pf_u(p, e, q->odd);
        p = pf_s(p, e, " db "); p = pf_u(p, e, ns_geo.data_blocks);
        p = pf_s(p, e, " roots "); p = pf_u(p, e, m->roots);
        if (q->hdr_word) {
            p = pf_s(p, e, "\nhdr "); p = pf_u(p, e, q->hdr_page); p = pf_s(p, e, " "); p = pf_x(p, e, q->hdr_word, 8);
            p = pf_s(p, e, " was "); p = pf_x(p, e, q->hdr_first, 8);
        }
        if (q->first_rc) {
            p = pf_s(p, e, "\n1st "); p = pf_i(p, e, q->first_rc); p = pf_s(p, e, " st "); p = pf_u(p, e, q->first_stage);
            p = pf_s(p, e, " "); p = pf_x(p, e, q->first_detail, 8);
        }
        if (m->roots) {
            p = pf_s(p, e, "\nroot "); p = pf_u(p, e, m->candidate[0].block);
            p = pf_s(p, e, " g "); p = pf_u(p, e, m->candidate[0].gen);
            p = pf_s(p, e, " k "); p = pf_u(p, e, m->candidate[0].key);
            p = pf_s(p, e, " m "); p = pf_u(p, e, g->mask[m->candidate[0].block % 2088u]);
        }
        if (q->fault) {
            p = pf_s(p, e, "\nrd "); p = pf_u(p, e, q->ce); p = pf_s(p, e, ":"); p = pf_x(p, e, q->row, 6);
            p = pf_s(p, e, " n"); p = pf_u(p, e, q->count); p = pf_s(p, e, " "); p = pf_i(p, e, q->fault_rc);
            p = pf_s(p, e, " /");
            for (unsigned k = 0; k < 4; ++k) { p = pf_s(p, e, " "); p = pf_i(p, e, q->by_count[k]); }
        }
        if (q->snapped) {
            for (unsigned k = 0; k < 4; ++k) { p = pf_s(p, e, k == 0 || k == 3 ? "\n" : " "); p = pf_x(p, e, q->rec[k], 8); }
            for (unsigned k = 1; k < 3; ++k) { p = pf_s(p, e, " "); p = pf_x(p, e, q->rec[k * 4], 8); }
            p = pf_s(p, e, "\n"); p = pf_x(p, e, q->rec[12], 8);
            for (unsigned k = 0; k < 2; ++k) { p = pf_s(p, e, " "); p = pf_x(p, e, q->data[k], 8); }
        }
    }
    *p = 0;
    return (int)(p - out);
}
