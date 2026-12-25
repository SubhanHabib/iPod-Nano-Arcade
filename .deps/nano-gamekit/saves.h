/* In-game saves, shared by every console: battery RAM, EEPROM, flash and memory cards, kept in
 * the files other emulators use ("Game.sav", "Game.srm", "Game.mcr"...). How they reach the
 * disk: nano_saves.h in the SDK.
 *
 *   gks_add(path, alternates, region);   once per save, after the game is loaded, before its first
 *                                        frame: reads the save into the game's memory
 *   gks_poll();                          every frame: writes a save once the game has finished it
 *   gks_flush();                         when the game ends (the pause menu calls it by itself)
 *
 * region gives the game's memory now, size 0 while the game has no save of that kind. loaded is
 * the size of the file that was read (0: none), for games whose save type shows up only later. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include "gamekit.h"
#include "nano_fs.h"
#include "nano_saves.h"

#define GKS_MAX 4
typedef uint8_t *(*gks_region)(uint32_t loaded, uint32_t *size);
/* Optional: places a read file itself, for a save whose place depends on the file. */
typedef void (*gks_place)(const uint8_t *data, uint32_t size);
struct gks_save {
    char path[NSV_PATH_MAX];
    gks_region region;
    struct nsv_base base;
    uint32_t loaded, size, crc;            /* what is stored */
    uint32_t at, part, pass, pass_size;    /* the check in progress, and the last whole one */
    uint32_t changed_us, first_us;
    uint8_t off, dirty;
};
static struct { struct gks_save s[GKS_MAX]; unsigned n, cur; uint32_t last_us, writes, fails; } gks;

/* "/Data/NES/Game.nes" to "/Data/NES/Game.sav"; a numbered slot's cart.bin to save.sav. */
static inline int gks_path(char out[NSV_PATH_MAX], const char *game, const char *ext) {
    size_t n = strlen(game), dir = n, dot = n;
    while (dir && game[dir - 1] != '/') --dir;
    for (size_t i = dir; i < n; ++i) if (game[i] == '.') dot = i;
    if (!strcmp(game + dir, "cart.bin")) { game = memcpy(out, game, dir); memcpy(out + dir, "save", 4); dot = dir + 4; }
    else { if (dot + strlen(ext) + 1 > NSV_PATH_MAX) return 0; memcpy(out, game, dot); }
    if (dot + strlen(ext) + 1 > NSV_PATH_MAX) return 0;
    strcpy(out + dot, ext);
    return 1;
}

static inline uint32_t gks_le(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
/* Arcade 1.1 and older kept Game Boy saves in an envelope of their own (sdk save.c): two copies,
 * the newer whole one counts. Moves the save to the front of d and returns its size. */
static inline uint32_t gks_old_envelope(uint8_t *d, uint32_t n) {
    uint32_t best = 0, len = 0; int from = -1;
    if (n != 32768u) return n;
    for (int s = 0; s < 2; ++s) {
        const uint8_t *b = d + s * 16384;
        uint32_t size = gks_le(b + 24), seq = gks_le(b + 16);
        if (memcmp(b, "NGSAVE1", 8) || size > NANO_FS_SAVE_MAX || nsv_crc(0, b + 64, size) != gks_le(b + 28)) continue;
        if (from < 0 || seq > best) { from = s; best = seq; len = size; }
    }
    if (from < 0) return n;
    memmove(d, d + from * 16384 + 64, len);
    return len;
}

static inline int gks_blank(const uint8_t *p, uint32_t n) {
    if (p[0] != 0 && p[0] != 0xff) return 0;
    for (uint32_t i = 1; i < n; ++i) if (p[i] != p[0]) return 0;
    return 1;
}
static inline void gks_say(const char *note) { gk.save_note = note; }

static inline int gks_write(struct gks_save *s) {
    uint32_t size = 0;
    uint8_t *p = s->region(s->loaded, &size);
    if (s->off || !p || !size) return 0;
    uint32_t crc = nsv_crc(0, p, size);
    s->dirty = 0; s->at = 0; s->pass = crc; s->pass_size = size;
    if (size == s->size && crc == s->crc) return 0;
    if (!s->size && gks_blank(p, size)) return 0;      /* nothing saved yet */
    gks.last_us = gk.A->usec() | 1u;
    if (!nano_saves_ready()) { gks_say("SAVING IS OFF"); ++gks.fails; return -1; }
    int rc = nano_saves_store(s->path, p, size, &s->base);
    if (rc) { gks_say(rc == -2 ? "REOPEN ARCADE TO SAVE" : "SAVE FAILED"); ++gks.fails; return -1; }
    s->size = size; s->crc = crc; ++gks.writes;
    gks_say(0);
    return 1;
}
static inline void gks_flush(void) { for (unsigned i = 0; i < gks.n; ++i) gks_write(&gks.s[i]); }

static inline void gks_add_placed(const char *path, const char *const *alt, gks_region region, gks_place place) {
    if (gks.n >= GKS_MAX || strlen(path) >= NSV_PATH_MAX) return;
    struct gks_save *s = &gks.s[gks.n++];
    memset(s, 0, sizeof *s);
    strcpy(s->path, path);
    s->region = region;
    gk.save = gks_flush;
    uint8_t *d = (uint8_t *)malloc(NSV_MAX_BYTES);
    if (!d) { s->off = 1; gks_say("SAVING IS OFF"); return; }
    int got = nano_saves_load(path, d, NSV_MAX_BYTES, &s->base);
    for (; !got && alt && *alt; ++alt) {
        struct nsv_base b;
        got = nano_saves_load(*alt, d, NSV_MAX_BYTES, &b);
        if (got && strcmp(*alt + strlen(*alt) - 4, ".bin")) { strcpy(s->path, *alt); s->base = b; }   /* keep using that file */
    }
    if (got < 0) { s->off = 1; gks_say("SAVE NOT READABLE"); }   /* never write over it */
    if (got > 0) {
        uint32_t n = (uint32_t)got > NSV_MAX_BYTES ? NSV_MAX_BYTES : (uint32_t)got, size = 0;
        n = gks_old_envelope(d, n);
        s->loaded = n;
        if (place) place(d, n);
        uint8_t *p = region(n, &size);
        if (!place && p) memcpy(p, d, n < size ? n : size);
        s->size = p && size ? size : n;
        s->crc = p && size ? nsv_crc(0, p, size) : nsv_crc(0, d, n);
    }
    free(d);
    s->pass = s->crc; s->pass_size = s->size;
}
static inline void gks_add(const char *path, const char *const *alt, gks_region region) { gks_add_placed(path, alt, region, 0); }

/* Reads 4 KiB of one save a frame. A save goes to the disk 2 s after its last change, at most
 * every 10 s, and once a minute in a game that never stops changing it. */
static inline void gks_poll(void) {
    if (!gks.n) return;
    struct gks_save *s = &gks.s[gks.cur];
    uint32_t size = 0, now = gk.A->usec();
    uint8_t *p = s->off ? 0 : s->region(s->loaded, &size);
    if (!p || !size) { s->at = 0; gks.cur = (gks.cur + 1u) % gks.n; return; }
    if (!s->at) s->part = 0;
    if (s->at < size) {
        uint32_t n = size - s->at > 4096u ? 4096u : size - s->at;
        s->part = nsv_crc(s->part, p + s->at, n);
        s->at += n;
    }
    if (s->at < size) return;
    if (s->part != s->pass || size != s->pass_size) { s->pass = s->part; s->pass_size = size; s->changed_us = now; }
    int differs = s->pass != s->crc || size != s->size;
    if (differs && !s->dirty) s->first_us = now;
    s->dirty = (uint8_t)differs;
    s->at = 0;
    if (differs && (now - s->changed_us > 2000000u || now - s->first_us > 60000000u) &&
        (!gks.last_us || now - gks.last_us > 10000000u)) gks_write(s);
    gks.cur = (gks.cur + 1u) % gks.n;
}
