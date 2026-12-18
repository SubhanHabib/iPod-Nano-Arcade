/* Arcade's game library: every console's games, found with the same rules (and the same
 * full paths) as that console's own core uses, so the core finds the game Arcade names. */
#pragma once
#include <stdint.h>
#include "nano_fs.h"
#include "string.h"

enum { C_PS1, C_N64, C_SNES, C_NES, C_GBA, C_GB, C_MD, C_SMS, C_GG, NCON };
typedef struct {
    const char *name, *upper, *badge, *core;   /* core: the folder under ARCADE_DIR */
    uint32_t bg, fg, art;                      /* card colour, its text; art: unused (the pads are full colour) */
    uint8_t sil, stick;                        /* stick: an analogue stick exists (tilt Analogue) */
} con_t;
static const con_t cons[NCON] = {   /* short names everywhere (approved): PS1 N64 SNES NES GBA GB Genesis SMS GG */
    {"PS1", "PS1", "PS1", "PS1", 0xc9cad1, 0x26262b, 0, SIL_PS, 1},
    {"N64", "N64", "N64", "N64", 0x26282e, 0xffffff, 0, SIL_N64, 1},
    {"SNES", "SNES", "SNES", "SNES", 0x7b6fc6, 0xffffff, 0, SIL_SNES, 0},
    {"NES", "NES", "NES", "NES", 0xd23a33, 0xffffff, 0, SIL_NES, 0},
    {"GBA", "GBA", "GBA", "GBA", 0x3b3492, 0xffffff, 0, SIL_GBA, 0},
    {"GB", "GB", "GB", "GameBoy", 0x93a63b, 0x1e2a0b, 0, SIL_GB, 0},
    {"Genesis", "GENESIS", "GENESIS", "Genesis", 0x8f1d22, 0xffffff, 0, SIL_GEN, 0},
    {"SMS", "SMS", "SMS", "MasterSystem", 0x2a2a2d, 0xffffff, 0, SIL_MS, 0},
    {"GG", "GG", "GG", "GameGear", 0x1d4e89, 0xffffff, 0, SIL_GG, 0},
};

#define MAXGAMES 1024
#define MAXLOOSE 200   /* files under their own names, per console (beside the numbered slots) */
typedef struct {
    uint8_t con;
    uint32_t size;      /* bytes, 0 = unknown */
    uint32_t h1, h2;    /* path hash: the key of its saved record */
    char name[96];
    char path[256];     /* as long as struct ngame_launch content[] */
} game_t;
static game_t games[MAXGAMES];
static int ngames, con_count[NCON];

static void hash_path(const char *s, uint32_t *a, uint32_t *b) {
    uint32_t x = 2166136261u, y = 0x9747b28cu;
    for (; *s; ++s) { x = (x ^ (uint8_t)*s) * 16777619u; y = (y ^ (uint8_t)*s) * 0x5bd1e995u; y ^= y >> 15; }
    *a = x; *b = y | 1u;
}
static game_t *add(int con, const char *path, const char *name, uint32_t size) {
    if (ngames >= MAXGAMES || strlen(path) >= sizeof games[0].path) return 0;
    game_t *g = &games[ngames++];
    memset(g, 0, sizeof *g);
    g->con = (uint8_t)con; g->size = size;
    memcpy(g->path, path, strlen(path) + 1);
    size_t k = strlen(name); if (k > sizeof g->name - 1) k = sizeof g->name - 1;
    memcpy(g->name, name, k); g->name[k] = 0;
    hash_path(path, &g->h1, &g->h2);
    con_count[con]++;
    return g;
}
static uint32_t fsize(const char *p) {
    nano_file_t *f = nano_fs_open(p);
    if (!f) return 0;
    uint32_t n = (uint32_t)nano_fs_size(f); nano_fs_close(f);
    return n ? n : 1;
}

/* library.txt lines. skip_empty 1: blank lines do not count (Genesis, SNES, SMS, PS1); 0: every
 * '\n' starts the next line (GB, GBA, NES) */
static char lib[40][48];
static void lib_read(const char *path, int n, int skip_empty) {
    static char buf[4096];
    memset(lib, 0, sizeof lib);
    nano_file_t *f = nano_fs_open(path);
    if (!f) return;
    int got = nano_fs_pread(f, 0, buf, sizeof buf - 1);
    nano_fs_close(f);
    if (got <= 0) return;
    int line = 0; unsigned k = 0;
    for (int i = 0; i < got && line < n; ++i) {
        char ch = buf[i];
        if (skip_empty ? (ch == '\n' || ch == '\r') : ch == '\n') {
            if (!skip_empty || k) { lib[line][k] = 0; ++line; k = 0; }
            continue;
        }
        if (ch == '\r') continue;
        if (k + 1 < sizeof lib[0] && ch >= 32 && ch < 127) lib[line][k++] = ch;
    }
}
/* One UTF-8 character; a bad byte is U+FFFD */
static const char *utf8_next(const char *s, uint32_t *c) {
    const unsigned char *p = (const unsigned char *)s;
    uint32_t v = *p++;
    int more = v >= 0xf0 ? 3 : v >= 0xe0 ? 2 : v >= 0xc0 ? 1 : 0;
    if (more) v &= 0x3fu >> more; else if (v >= 0x80) v = 0xfffd;
    while (more--) { if ((*p & 0xc0) != 0x80) { v = 0xfffd; break; } v = v << 6 | (*p++ & 63); }
    *c = v;
    return (const char *)p;
}
/* A file name for the screen: the fonts have ASCII only, so accented letters lose their accents
 * (the path keeps the real bytes). Writes at most cap - 1 characters of s[0..len). */
static void display_name(char *o, const char *s, size_t len, unsigned cap) {
    static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";   /* U+00C0.. */
    static const char latinA[] =   /* U+0100..U+017F */
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    unsigned k = 0;
    for (const char *end = s + len; s < end && k + 1 < cap;) {
        uint32_t c;
        s = utf8_next(s, &c);
        char d = '?';
        if (c >= 32 && c < 127) d = (char)c;
        else if (c >= 0x300 && c < 0x370) continue;   /* a combining accent (Mac names are decomposed) */
        else if (c >= 0xc0 && c <= 0xff) d = latin1[c - 0xc0];
        else if (c >= 0x100 && c <= 0x17f) d = latinA[c - 0x100];
        else if (c == 0xa0) d = ' ';
        else if (c == 0x2018 || c == 0x2019) d = '\'';
        else if (c == 0x201c || c == 0x201d) d = '"';
        else if (c >= 0x2010 && c <= 0x2015) d = '-';
        o[k++] = d;
    }
    o[k] = 0;
}
static void slot2(char *p, int at, int i) { p[at] = (char)('0' + i / 10); p[at + 1] = (char)('0' + i % 10); }
/* "Game 07" style fallback names */
static void numbered(char *o, const char *pre, int i) { size_t k = strlen(pre); memcpy(o, pre, k); slot2(o, (int)k, i); o[k + 2] = 0; }
/* printable header bytes, runs of spaces folded */
static void clean(char *o, const char *t, int n, unsigned cap) {
    unsigned k = 0;
    for (int j = 0; j < n && k + 1 < cap; ++j)
        if (t[j] >= 32 && t[j] < 127 && !(t[j] == ' ' && (k == 0 || o[k - 1] == ' '))) o[k++] = t[j];
    while (k && o[k - 1] == ' ') --k;
    if (!k) o[k++] = '?';
    o[k] = 0;
}

static void scan_gb(void) {
    lib_read("/Data/GameBoy/library.txt", 32, 0);
    for (int i = 0; i < 32; ++i) {
        char p[40] = "/Data/GameBoy/Games/00/cart.bin"; slot2(p, 20, i);
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        uint32_t size = (uint32_t)nano_fs_size(f);
        char h[0x50];
        int ok = nano_fs_pread(f, 0x100, h, sizeof h) == (int)sizeof h;
        nano_fs_close(f);
        if (!ok) continue;
        char t[48];
        if (lib[i][0]) memcpy(t, lib[i], sizeof t);
        else { unsigned k = 0; for (unsigned j = 0x34; j < 0x44 && h[j] >= 32 && h[j] < 127; ++j) t[k++] = h[j]; if (!k) t[k++] = '?'; t[k] = 0; }
        add(C_GB, p, t, size);
    }
}
static void scan_gba(void) {
    static const char *const slots[] = {
        "/Data/Advance/Games/00/cart.bin", "/Data/Advance/Games/01/cart.bin", "/Data/Advance/Games/02/cart.bin",
        "/Data/Advance/Games/03/cart.bin", "/Data/Advance/Games/04/cart.bin", "/Data/Advance/Games/05/cart.bin",
        "/Data/Advance/Games/06/cart.bin", "/Data/Advance/Games/07/cart.bin",
        "/Apps/Data/GBA/game.gba",
    };
    lib_read("/Data/Advance/library.txt", 8, 0);
    for (int i = 0; i < 9; ++i) {
        nano_file_t *f = nano_fs_open(slots[i]);
        if (!f) continue;
        uint32_t size = (uint32_t)nano_fs_size(f);
        char t[48], h[12];
        if (i < 8 && lib[i][0]) memcpy(t, lib[i], sizeof t);
        else if (nano_fs_pread(f, 0xa0, h, 12) == 12) { unsigned k = 0; for (; k < 12 && h[k] >= 32 && h[k] < 127; ++k) t[k] = h[k]; if (!k) t[k++] = '?'; t[k] = 0; }
        else memcpy(t, "?", 2);
        nano_fs_close(f);
        add(C_GBA, slots[i], t, size);
    }
}
static void scan_md(void) {
    lib_read("/Data/Genesis/library.txt", 6, 1);
    for (int i = 0; i < 6; ++i) {
        char p[40] = "/Data/Genesis/Games/00/cart.bin"; slot2(p, 20, i);
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        uint32_t size = (uint32_t)nano_fs_size(f);
        char t[48], h[48];
        if (lib[i][0]) memcpy(t, lib[i], sizeof t);
        else if (nano_fs_pread(f, 0x150, h, 48) == 48) clean(t, h, 48, 40);
        else memcpy(t, "?", 2);
        nano_fs_close(f);
        add(C_MD, p, t, size);
    }
}
static void scan_nes(void) {
    lib_read("/Data/NES/library.txt", 12, 0);
    for (int i = 0; i < 12; ++i) {
        char p[40] = "/Data/NES/Games/00/cart.bin"; slot2(p, 16, i);
        uint32_t size = fsize(p);
        if (!size) continue;
        char t[48];
        if (lib[i][0]) memcpy(t, lib[i], sizeof t);
        else numbered(t, "Game ", i);
        add(C_NES, p, t, size);
    }
}
static void scan_snes(void) {
    lib_read("/Data/SNES/library.txt", 12, 1);
    for (int i = 0; i < 12; ++i) {
        char p[40] = "/Data/SNES/Games/00/cart.sfc"; slot2(p, 17, i);
        nano_file_t *f = nano_fs_open(p);
        if (!f) continue;
        uint32_t size = (uint32_t)nano_fs_size(f);
        char t[48];
        if (lib[i][0]) memcpy(t, lib[i], sizeof t);
        else {   /* LoROM 0x7fc0 or HiROM 0xffc0 title, after an optional 512-byte header */
            uint32_t skip = (size & 0x7fff) == 0x200 ? 0x200u : 0u;
            static const uint32_t at[2] = {0x7fc0, 0xffc0};
            t[0] = 0;
            for (int hh = 0; hh < 2 && !t[0]; ++hh) {
                char h[21];
                if (nano_fs_pread(f, skip + at[hh], h, 21) != 21) continue;
                int ok = 1;
                for (int j = 0; j < 21; ++j) if (h[j] && (h[j] < 32 || h[j] >= 127)) ok = 0;
                if (ok) { clean(t, h, 21, 40); if (t[0] == '?') t[0] = 0; }
            }
            if (!t[0]) memcpy(t, "?", 2);
        }
        nano_fs_close(f);
        add(C_SNES, p, t, size);
    }
}

/* each console's top folder listing, for the disk diagnostic (arcade.c disk_diag) */
static int scan_ok, scan_bad, scan_rc;
static int top_list(const char *dir, int (*each)(void *, const char *, int), void *arg) {
    int rc = nano_fs_list(dir, each, arg);
    if (rc) { ++scan_bad; scan_rc = rc; } else ++scan_ok;
    return rc;
}
/* folder listings (callbacks may not open files: collect names, then act). Hidden files and a
 * Mac's "._" companions are skipped. */
#define SCAN_MAX 256
struct scan { char found[SCAN_MAX][240]; uint8_t dir[SCAN_MAX]; unsigned n; int (*want)(const char *); };
static int ci_is(const char *a, const char *b) {
    for (; *a && (*a | 32) == (*b | 32); ++a, ++b) ;
    return !*a && !*b;
}
static int scan_one(void *arg, const char *name, int is_dir) {
    struct scan *sc = (struct scan *)arg;
    if (name[0] == '.' || sc->n >= SCAN_MAX || strlen(name) >= sizeof sc->found[0]) return 0;
    if (!is_dir && !sc->want(name)) return 0;
    if (is_dir && ci_is(name, "Games")) return 0;   /* the numbered slots */
    for (unsigned i = 0; i < sc->n; ++i) if (!strcmp(sc->found[i], name)) return 0;   /* NanoEmu lists a folder once per file */
    memcpy(sc->found[sc->n], name, strlen(name) + 1); sc->dir[sc->n++] = is_dir != 0;
    return 0;
}
static int ext_is(const char *n, const char *e) {   /* case-insensitive ".ext" */
    size_t k = strlen(n), m = strlen(e);
    if (k <= m + 1 || n[k - m - 1] != '.') return 0;
    for (size_t i = 0; i < m; ++i) if ((n[k - m + i] | 32) != e[i]) return 0;
    return 1;
}
static int is_ascii(const char *s) { while (*s) if ((unsigned char)*s++ >= 128) return 0; return 1; }
static int want_gb(const char *n) { return ext_is(n, "gb") || ext_is(n, "gbc"); }
static int want_gba(const char *n) { return ext_is(n, "gba"); }
static int want_md(const char *n) { return ext_is(n, "md") || ext_is(n, "gen") || ext_is(n, "bin"); }
static int want_nes(const char *n) { return ext_is(n, "nes"); }
static int want_snes(const char *n) { return ext_is(n, "sfc") || ext_is(n, "smc"); }
static int want_sms(const char *n) { return ext_is(n, "sms") || ext_is(n, "gg") || ext_is(n, "sg"); }
/* PS1 and N64 cores are not rebuilt with this change and open ASCII paths only */
static int want_cue(const char *n) { return ext_is(n, "cue") && is_ascii(n); }
static int want_n64(const char *n) { return (ext_is(n, "z64") || ext_is(n, "v64") || ext_is(n, "n64")) && is_ascii(n); }
/* the file name without the extension, as the screen can show it */
static void file_title(char *o, const char *file) {
    const char *dot = strrchr(file, '.');
    display_name(o, file, dot ? (size_t)(dot - file) : strlen(file), sizeof games[0].name);
}
static void add_file(int con, const char *dir, const char *file, uint32_t (*size_of)(const char *)) {
    char p[256], t[96];
    if (strlen(dir) + 1 + strlen(file) >= sizeof p) return;
    strcpy(p, dir); strcat(p, "/"); strcat(p, file);
    uint32_t size = size_of(p);
    if (!size && con != C_PS1) return;   /* cannot be opened */
    file_title(t, file);
    add(con, p, t, size);
}
/* files in `top` and, with `deep`, in its subfolders (one level, not Games) */
static void scan_tree(int con, const char *top, int (*want)(const char *), int max_total, uint32_t (*size_of)(const char *), int deep) {
    static struct scan a, b;
    int before = con_count[con];
    a.n = 0; a.want = want;
    if (top_list(top, scan_one, &a) != 0) return;
    for (unsigned i = 0; i < a.n; ++i)
        if (!a.dir[i] && con_count[con] - before < max_total) add_file(con, top, a.found[i], size_of);
    for (unsigned i = 0; deep && i < a.n; ++i) {
        char sub[256];
        if (!a.dir[i] || (con == C_PS1 && !is_ascii(a.found[i])) || strlen(top) + 1 + strlen(a.found[i]) >= sizeof sub) continue;
        strcpy(sub, top); strcat(sub, "/"); strcat(sub, a.found[i]);
        b.n = 0; b.want = want;
        if (nano_fs_list(sub, scan_one, &b) != 0) continue;
        for (unsigned j = 0; j < b.n; ++j)
            if (!b.dir[j] && con_count[con] - before < max_total) add_file(con, sub, b.found[j], size_of);
    }
}
/* files under their own names, beside the numbered slots */
static void scan_loose(int con, const char *top, int (*want)(const char *)) { scan_tree(con, top, want, MAXLOOSE, fsize, 1); }
static void scan_sms(int con) {
    const char *data = con == C_GG ? "/Data/GameGear" : "/Data/MasterSystem";
    char lp[48]; strcpy(lp, data); strcat(lp, "/library.txt");
    lib_read(lp, 16, 1);
    for (int i = 0; i < 16; ++i) {
        char p[64]; strcpy(p, data); strcat(p, "/Games/00/cart.bin");
        slot2(p, (int)strlen(data) + 7, i);
        uint32_t size = fsize(p);
        if (!size) continue;
        char t[48];
        if (lib[i][0]) memcpy(t, lib[i], sizeof t); else numbered(t, "Game ", i);
        add(con, p, t, size);
    }
    scan_loose(con, data, want_sms);
}
/* a .cue's size: its first FILE "x.bin" beside it */
static uint32_t cue_size(const char *cue) {
    char buf[512];
    nano_file_t *f = nano_fs_open(cue);
    if (!f) return 0;
    int n = nano_fs_pread(f, 0, buf, sizeof buf - 1);
    nano_fs_close(f);
    if (n <= 0) return 0;
    buf[n] = 0;
    char *q = strstr(buf, "FILE \"");
    if (!q) return 0;
    q += 6;
    char *e = strchr(q, '"');
    if (!e) return 0;
    const char *slash = strrchr(cue, '/');
    char p[200];
    size_t a = (size_t)(slash - cue) + 1, b = (size_t)(e - q);
    if (a + b + 1 > sizeof p) return 0;
    memcpy(p, cue, a); memcpy(p + a, q, b); p[a + b] = 0;
    return fsize(p);
}
static void scan_ps1(void) {
    static const char *const legacy[] = { "/Data/PS1/Games/00", "/Data/PS1/Games/01", "/Data/PS1/Games/02", "/Data/PS1/Games/03", "/Data/PS1" };
    lib_read("/Data/PS1/library.txt", 4, 1);
    for (int i = 0; i < 5; ++i) {
        char p[64]; strcpy(p, legacy[i]); strcat(p, "/disc.idx");
        if (!fsize(p)) continue;
        char t[48];
        if (i < 4 && lib[i][0]) memcpy(t, lib[i], sizeof t);
        else if (i == 4) memcpy(t, "Disc in /Data/PS1", 18);
        else numbered(t, "Disc ", i);
        add(C_PS1, legacy[i], t, 0);
    }
    scan_tree(C_PS1, "/Data/PS1", want_cue, 40, cue_size, 1);
}
static void scan_n64(void) { scan_tree(C_N64, "/Data/N64", want_n64, 40, fsize, 0); }   /* the core lists the top folder only */
/* step 0..NCON-1: one console (for the progress bar) */
/* ARCADE_HIDE_EXPERIMENTAL: a build without PS1 and N64 (their code stays, they are just not listed) */
#ifdef ARCADE_HIDE_EXPERIMENTAL
#define CON_HIDDEN(c) ((c) == C_PS1 || (c) == C_N64)
#else
#define CON_HIDDEN(c) 0
#endif
static void scan_step(int con) {
    if (CON_HIDDEN(con)) return;
    switch (con) {
    case C_PS1: scan_ps1(); break;
    case C_N64: scan_n64(); break;
    case C_SNES: scan_snes(); scan_loose(con, "/Data/SNES", want_snes); break;
    case C_NES: scan_nes(); scan_loose(con, "/Data/NES", want_nes); break;
    case C_GBA: scan_gba(); scan_loose(con, "/Data/Advance", want_gba); break;
    case C_GB: scan_gb(); scan_loose(con, "/Data/GameBoy", want_gb); break;
    case C_MD: scan_md(); scan_loose(con, "/Data/Genesis", want_md); break;
    case C_SMS: scan_sms(C_SMS); break;
    case C_GG: scan_sms(C_GG); break;
    }
}
