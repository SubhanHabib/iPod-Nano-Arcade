/* Arcade: the NanoOS front end. One portrait (240x432) app with every console's games:
 * home (Continue + consoles), a game list per console, settings (defaults for every game)
 * and game settings (per-game overrides). Picking a game fills the kernel's launch block
 * (gameabi.h struct ngame_launch, API v33) with the console's core, the game's path and its
 * settings, and returns: the kernel runs the core, then loads Arcade again.
 * Settings and recents persist in ARCADE_DIR/settings.bin (/Apps/Data/Arcade, or ArcadeBeta) (a 32 KiB zero-filled file,
 * nano_fs_save_*). The cores live in ARCADE_DIR/<Console>/game.bin. */
#include "nano_app.h"
#include "nano_fs.h"
#include "nano_heap.h"
#include "string.h"
#include "stddef.h"
#include "stdlib.h"
#include "gameabi.h"
#include "ui.h"
#include "start_art.h"
#include "library.h"

#define ARCADE_VERSION "1.0"
#define ARCADE_AUTHOR "NotSoConceptual"
#ifndef ARCADE_DIR   /* the app's own data folder; the Makefile sets it from ARCADE_DATA */
#define ARCADE_DIR "/Apps/Data/Arcade"
#endif
#define SAVE_PATH ARCADE_DIR "/settings.bin"

static const struct nanoos_api *A;
#ifdef ARCADE_TOUCHDBG
static int dbg_n, dbg_x, dbg_y, dbg_hot;
#endif
static struct ngame_launch *L;

/* ---------- colours (v2 mock) ---------- */
#define BG 0x0b0b0d
#define GROUP 0x1c1c1f
#define DIVIDER 0x2a2a2e
#define GREY 0x8e8e93
#define FOOT 0x636366
#define GREEN 0x30d158
#define LIGHTGREY 0xc7c7cc
static int light(uint32_t c) { return ((c >> 16 & 255) * 3 + (c >> 8 & 255) * 6 + (c & 255)) > 1500; }

/* ---------- settings and records (saved) ---------- */
enum { SP_STOCK, SP_SAFE, SP_TURBO };
static const uint32_t speed_profile[3] = {0, 5, 4};          /* kernel main.c profiles[] */
static const char *const speed_name[3] = {"Stock", "Safe", "Turbo"};
static const char *const tilt_name[3] = {"Off", "Left-Right", "Analogue"};
static const char *const ctrl_name[2] = {"Digital", "DualShock"};
enum { OV_SPEED, OV_SCREEN, OV_TILT, OV_FPS, OV_CTRL, NOV };
typedef struct { uint32_t h1, h2, seq; int8_t ov[NOV]; uint8_t fav; uint8_t rsv[2]; } rec_t;   /* ov -1 = default */
#define MAXREC 600
#define SAVE_MAGIC 0x56414341u   /* "ACAV" */
#define SAVE_VERSION 1u
static struct save {
    uint32_t magic, version;
    uint8_t speed, screen, fps, tilt, sound, debug, sort, rsv;
    uint32_t seq, nrec;
    rec_t rec[MAXREC];
} sv;
static int save_state;   /* 1 saving works, 0 not (settings.bin missing), -1 not tried */
static int save_dirty;
static void defaults(void) {
    memset(&sv, 0, sizeof sv);
    sv.magic = SAVE_MAGIC; sv.version = SAVE_VERSION;
    sv.speed = SP_TURBO; sv.screen = 0; sv.fps = 0; sv.tilt = 0; sv.sound = 1; sv.debug = 0;
}
static uint32_t save_bytes(void) { return (uint32_t)(offsetof(struct save, rec) + sv.nrec * sizeof(rec_t)); }

#ifdef NANO_EMU_FILES_ADDR
/* NanoEmu: the file table in RAM is the disk. settings.bin's bytes there hold
 * {u32 magic "EMSV", u32 len, blob}: it survives Arcade relaunches within one emulator run
 * (and a pmemsave of the table carries it to the next) */
static uint8_t *emu_file(uint32_t *cap) {
    uint32_t *t = (uint32_t *)(uintptr_t)NANO_EMU_FILES_ADDR;
    if (t[0] != 0x554d454eu) return 0;
    for (uint32_t i = 0; i < t[1]; ++i) {
        const char *p = (const char *)(t + 4) + i * 128;
        if (!strcmp(p, SAVE_PATH)) { const uint32_t *e = (const uint32_t *)(p + 120); *cap = e[1]; return (uint8_t *)t + e[0]; }
    }
    return 0;
}
#endif
static void save_load(void) {
    defaults();
    uint32_t len = 0;
    static struct save in;
#ifdef NANO_EMU_FILES_ADDR
    uint32_t cap = 0; uint8_t *f = emu_file(&cap);
    save_state = f && cap >= 8 + sizeof sv ? 1 : 0;
    if (save_state && ((uint32_t *)f)[0] == 0x56534d45u) { len = ((uint32_t *)f)[1]; if (len <= sizeof in) memcpy(&in, f + 8, len); else len = 0; }
#else
    uint32_t id = 0x41524341u;   /* "ACRA" */
    int rc = nano_fs_save_open(SAVE_PATH, id, SAVE_VERSION);
    save_state = rc >= 0;
    if (rc == 0 && nano_fs_save_load(&in, sizeof in, &len) != 0) len = 0;
#endif
    if (len >= offsetof(struct save, rec) && in.magic == SAVE_MAGIC && in.version == SAVE_VERSION && in.nrec <= MAXREC &&
        len >= offsetof(struct save, rec) + in.nrec * sizeof(rec_t)) {
        memcpy(&sv, &in, offsetof(struct save, rec) + in.nrec * sizeof(rec_t));
        if (sv.speed > 2) sv.speed = SP_TURBO;
        if (sv.tilt > 2) sv.tilt = 0;
        if (sv.sort > 2) sv.sort = 0;
    }
}
static void save_flush(void) {
    if (!save_dirty || save_state <= 0) return;
    save_dirty = 0;
#ifdef NANO_EMU_FILES_ADDR
    uint32_t cap = 0; uint8_t *f = emu_file(&cap);
    if (!f) return;
    ((uint32_t *)f)[0] = 0x56534d45u; ((uint32_t *)f)[1] = save_bytes();
    memcpy(f + 8, &sv, save_bytes());
#else
    if (nano_fs_save_store(&sv, save_bytes()) != 0) save_state = 0;
#endif
}
static void changed(void) { save_dirty = 1; }

static rec_t *rec_of(const game_t *g, int make) {
    for (uint32_t i = 0; i < sv.nrec; ++i) if (sv.rec[i].h1 == g->h1 && sv.rec[i].h2 == g->h2) return &sv.rec[i];
    if (!make) return 0;
    if (sv.nrec == MAXREC) {   /* full: forget the least recently played record */
        uint32_t lo = 0;
        for (uint32_t i = 1; i < sv.nrec; ++i) if (sv.rec[i].seq < sv.rec[lo].seq) lo = i;
        sv.rec[lo] = sv.rec[--sv.nrec];
    }
    rec_t *r = &sv.rec[sv.nrec++];
    memset(r, 0, sizeof *r);
    r->h1 = g->h1; r->h2 = g->h2;
    for (int i = 0; i < NOV; ++i) r->ov[i] = -1;
    return r;
}
static int ov(const game_t *g, int i) { rec_t *r = rec_of(g, 0); return r ? r->ov[i] : -1; }
static int can_analogue(const game_t *g, int ctrl) { return g->con == C_N64 || (g->con == C_PS1 && ctrl == 1); }
/* the setting a game plays with: its override, else the default */
static int eff(const game_t *g, int i) {
    int o = ov(g, i);
    switch (i) {
    case OV_SPEED: return o >= 0 ? o : sv.speed;
    case OV_SCREEN: return o >= 0 ? o : sv.screen;
    case OV_FPS: return o >= 0 ? o : sv.fps;
    case OV_CTRL: return o >= 0 ? o : 0;
    case OV_TILT: {
        int t = o >= 0 ? o : sv.tilt;
        if (t == 2 && !can_analogue(g, eff(g, OV_CTRL))) t = 1;   /* no stick: Analogue steers left-right */
        return t;
    }
    }
    return 0;
}
static uint32_t seq_of(const game_t *g) { rec_t *r = rec_of(g, 0); return r ? r->seq : 0; }
static int fav_of(const game_t *g) { rec_t *r = rec_of(g, 0); return r && r->fav; }
static int recent_rank(const game_t *g) {   /* 0 = last played, ... ; 99 never played */
    uint32_t s = seq_of(g);
    if (!s) return 99;
    int rank = 0;
    for (uint32_t i = 0; i < sv.nrec; ++i) if (sv.rec[i].seq > s) ++rank;
    return rank;
}

/* ---------- screens ---------- */
enum { S_HOME, S_LIST, S_SETTINGS, S_GAME };
static int screen = S_HOME, list_con = -1, game_sel = -1, game_back = S_HOME;
static int scroll[4], content_h[4];
static int order[MAXGAMES], norder;
static int hero = -1;   /* the Continue game */
static char toast[64];
static int mount_rc;
static int ro_mount;   /* mounted read-only (reused-block or recovered mount): saves fail until a restart */
static char disk_diag[64];   /* disk_check */
static char disk_probe[2600]; /* no games: what /Data holds; then the mount report (test build) */
#define ARCADE_TEST_TAG "Test build 2"
static uint32_t toast_until;

static int ci_cmp(const char *a, const char *b) {
    for (;; ++a, ++b) {
        int x = *a | (*a >= 'A' && *a <= 'Z' ? 32 : 0), y = *b | (*b >= 'A' && *b <= 'Z' ? 32 : 0);
        if (x != y || !x) return x - y;
    }
}
static uint32_t list_seq[MAXGAMES];   /* seq_of per game, for the Recent order (build_list) */
static int before(int a, int b) {   /* list order */
    if (sv.sort == 1) {
        uint32_t sa = list_seq[a], sb = list_seq[b];
        if (sa != sb) return sa > sb;
    }
    return ci_cmp(games[a].name, games[b].name) < 0;
}
/* list rows (game_row): height from the title's line count */
#define GROW_H 44         /* one title line */
#define GROW_H2 60        /* two title lines */
static uint8_t row_lines[MAXGAMES];   /* title lines per game for the current list (build_list) */
static int row_tx(void) { return list_con < 0 ? 10 + 46 : 10 + 14; }
static int row_tw(void) { return 230 - 22 - 18 - row_tx(); }   /* room kept for the heart */
static int row_h(int gi) { return row_lines[gi] > 1 ? GROW_H2 : GROW_H; }
static void build_list(void) {
    norder = 0;
    for (int i = 0; i < ngames; ++i) {
        if (list_con >= 0 && games[i].con != list_con) continue;
        if (sv.sort == 2 && !fav_of(&games[i])) continue;
        if (sv.sort == 1) list_seq[i] = seq_of(&games[i]);
        int j = norder++;
        while (j > 0 && before(i, order[j - 1])) { order[j] = order[j - 1]; --j; }
        order[j] = i;
    }
    char t[2][64];   /* row heights: the title's lines at this list's width */
    for (int r = 0; r < norder; ++r) row_lines[order[r]] = (uint8_t)wrap(&F13B, games[order[r]].name, row_tw(), 2, t);
}
static void find_hero(void) {
    hero = -1; uint32_t best = 0;
    for (int i = 0; i < ngames; ++i) { uint32_t s = seq_of(&games[i]); if (s > best) { best = s; hero = i; } }
}
static int find_game(const char *path) {
    for (int i = 0; i < ngames; ++i) if (!strcmp(games[i].path, path)) return i;
    return -1;
}
static void say(const char *s) { size_t k = strlen(s); if (k > 63) k = 63; memcpy(toast, s, k); toast[k] = 0; toast_until = A->usec() + 3000000u; }

/* ---------- layout pass: one function per screen draws, or finds what is under a point ---------- */
static int drawing, hit_x, hit_y, hit_id, hot_id = -1;
enum { ID_GEAR = 1, ID_BACK, ID_HERO, ID_CHIP, ID_CON = 0x100, ID_GAME = 0x1000, ID_ROW = 0x2000, ID_SEG = 0x3000, ID_PLAY = 0x4000, ID_FAV };
/* box(): the item's hit rectangle, which callers make bigger than what they draw: out to the
   screen's sides, gaps between neighbours split half and half, so taps never fall between
   items. Later boxes win (a row's segments over the row). */
static int box(int id, int x0, int y0, int x1, int y1) {   /* hit test; returns 1 if this box is pressed */
    if (!drawing && hit_x >= x0 && hit_x < x1 && hit_y >= y0 && hit_y < y1 && hit_y >= cy0 && hit_y < cy1) hit_id = id;
    return drawing && id == hot_id;
}
static uint32_t pressed(uint32_t c, int on) { return on ? mix(light(c) ? 0x000000 : 0xffffff, c, 40) : c; }

static void size_text(uint32_t b, char *o) {
    uint32_t v = b >= (1u << 20) ? (b + (1u << 19)) >> 20 : (b + 512) >> 10;
    char t[12]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) *o++ = t[--k];
    strcpy(o, b >= (1u << 20) ? " MB" : " KB");
}
static void count_text(int n, const char *one, const char *many, char *o) {
    char t[12]; int k = 0; unsigned v = (unsigned)n;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) *o++ = t[--k];
    *o++ = ' '; strcpy(o, n == 1 ? one : many);
}
static void upper(char *o, const char *s) { for (; *s; ++s) *o++ = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s; *o = 0; }

/* round button with an icon (back, gear, favourite) */
static void round_btn(int id, int x, int y, uint32_t bg, const ar_art *ic, uint32_t fg) {
    int on = box(id, x - 10, y - 7, x + 40, y + 37);   /* 30 px disc, 50 x 44 hit */
    if (!drawing) return;
    disc(x + 15, y + 15, 15, pressed(bg, on));
    icon(ic, x + 15 - ic->w / 2, y + 15 - ic->h / 2, fg);
}

/* the Continue card / a console card / a game cover: a flat colour, a silhouette, text */
static void hero_card(int y) {
    const game_t *g = &games[hero]; const con_t *c = &cons[g->con];
    int x0 = 10, x1 = 230, y1 = y + 118;
    int on = box(ID_HERO, 0, y, UW, y1 + 6);
    if (!drawing) return;
    uint32_t bg = pressed(c->bg, on), fg = c->fg, dim = mix(fg, bg, 170);
    int ocx0 = cx0, ocy0 = cy0, ocx1 = cx1, ocy1 = cy1;
    clip(x0 > ocx0 ? x0 : ocx0, y > ocy0 ? y : ocy0, x1 < ocx1 ? x1 : ocx1, y1 < ocy1 ? y1 : ocy1);
    fill(x0, y, x1, y1, bg);
    sil(sil_hero[c->sil], x1 + 8 - sil_hero[c->sil]->w, y + 8);
    char k[48]; strcpy(k, "CONTINUE \x01 "); strcat(k, c->upper);
    text(&F9B, 22, y + 12, k, dim, 1);
    char lines[3][64];
    int n = wrap(&F16B, g->name, 140, 3, lines);
    for (int i = 0; i < n; ++i) text(&F16B, 22, y + 27 + i * 18, lines[i], fg, 0);
    /* Play pill */
    uint32_t pb = light(c->bg) ? 0x1c1c20 : 0xffffff, pf = light(c->bg) ? 0xffffff : 0x000000;
    int pw = 13 + 10 + 5 + text_w(&F12B, "Play", 0) + 13, px1 = x1 - 12, py1 = y1 - 12;
    rrect(px1 - pw, py1 - 30, px1, py1, 15, pb);
    icon(&ic_play, px1 - pw + 13, py1 - 20, pf);
    text(&F12B, px1 - pw + 28, py1 - 23, "Play", pf, 0);
    clip(ocx0, ocy0, ocx1, ocy1);
    rcut(x0, y, x1, y1, 16, BG);
}
static void con_card(int id, int con, int x0, int y0, int x1, int y1) {
    int on = box(id, x0 < 120 ? 0 : 120, y0 - 3, x0 < 120 ? 120 : UW, y1 + 4);   /* the 7 px gaps split */
    if (!drawing || y1 < cy0 || y0 >= cy1) return;
    uint32_t bg, fg; int s; const char *name; int count;
    if (con < 0) { bg = GROUP; fg = 0xffffff; s = SIL_JOY; name = "All games"; count = ngames; }
    else { bg = cons[con].bg; fg = cons[con].fg; s = cons[con].sil; name = cons[con].name; count = con_count[con]; }
    bg = pressed(bg, on);
    int ocx0 = cx0, ocy0 = cy0, ocx1 = cx1, ocy1 = cy1;
    clip(x0 > ocx0 ? x0 : ocx0, y0 > ocy0 ? y0 : ocy0, x1 < ocx1 ? x1 : ocx1, y1 < ocy1 ? y1 : ocy1);
    fill(x0, y0, x1, y1, bg);
    const ar_art *a = sil_card[s];
    sil(a, x1 + 4 - a->w, y1 + 2 - a->h);
    char lines[2][64];
    int n = wrap(&F13B, name, x1 - x0 - 18, 2, lines);
    for (int i = 0; i < n; ++i) text(&F13B, x0 + 9, y0 + 7 + i * 15, lines[i], fg, 0);
    char t[24]; count_text(count, "game", "games", t);
    text(&F10B, x0 + 9, y0 + 9 + n * 15, t, mix(fg, bg, 180), 0);
    clip(ocx0, ocy0, ocx1, ocy1);
    rcut(x0, y0, x1, y1, 13, BG);
}
/* one game in the list: a row of a grouped list with the title (word-wrapped to 2 lines,
   "..." at the end of line 2), the size or "Last played" and a chevron, the text block
   centred in the row. All games adds a small console tile on the left; a console's own list
   shows the console once, in its header. `first`/`last` round the group's ends when pressed. */
static void game_row(int id, int gi, int y0, int first, int last) {
    int x0 = 10, x1 = 230, h = row_h(gi), y1 = y0 + h;
    int on = box(id, 0, y0 - (first ? 4 : 0), UW, y1 + (last ? 6 : 0));
    if (!drawing || y1 < cy0 || y0 >= cy1) return;
    const game_t *g = &games[gi]; const con_t *c = &cons[g->con];
    if (on) {
        fill(x0, y0 + (first ? 13 : 0), x1, y1 - (last ? 13 : 0), 0x26262a);
        if (first) rrect(x0, y0, x1, y0 + 26, 13, 0x26262a);
        if (last) rrect(x0, y1 - 26, x1, y1, 13, 0x26262a);
    }
    int tx = row_tx();
    if (!first) fill(tx, y0, x1, y0 + 1, DIVIDER);
    if (list_con < 0) {   /* All games: the console's tile, 27 px */
        int ty = y0 + h / 2 - 14;
        rrect(x0 + 10, ty, x0 + 37, ty + 27, 7, c->bg);
        const ar_art *a = sil_mini[c->sil];
        sil(a, x0 + 24 - a->w / 2, ty + 14 - a->h / 2);
    }
    char line[2][64];
    int n = wrap(&F13B, g->name, row_tw(), 2, line);
    int top = y0 + (h - (n * 16 + 16)) / 2;
    for (int i = 0; i < n; ++i) text(&F13B, tx, top + i * 16, line[i], 0xffffff, 0);
    int rank = recent_rank(g), sx = tx, my = top + n * 16 + 2;
    char meta[24];
    if (rank == 0) { disc(sx + 4, my + 7, 4, GREEN); sx += 12; strcpy(meta, "Last played"); }
    else if (g->size) size_text(g->size, meta); else strcpy(meta, "Disc");
    text(&F11, sx, my, meta, GREY, 0);
    if (fav_of(g)) icon(&ic_heart, x1 - 38, y0 + h / 2 - 6, 0xff6b8b);
    text(&F13, x1 - 16, y0 + h / 2 - F13.h / 2, "\x03", 0x5a5a5f, 0);
}

/* a header's big title */
static void title(int x, int cy, const ar_font *f, const char *s, uint32_t c) { if (drawing) text(f, x, cy - f->asc / 2 - 4, s, c, 0); }
static void label(int y, const char *s) { if (drawing) text(&F10B, 12, y, s, GREY, 1); }

static void home(void) {
    int s = scroll[S_HOME], y = 46 - s;
    clip(0, 44, UW, UH);
    if (hero >= 0) { hero_card(y); y += 118 + 12; } else y += 4;
    char t[48], n[24]; count_text(ngames, "game", "games", n); upper(t, "Consoles \x01 "); strcat(t, n);
    for (char *p = t; *p; ++p) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    label(y, t); y += 18;
    int k = 0;
    for (int i = 0; i <= NCON; ++i) {
        if (i > 0 && CON_HIDDEN(i - 1)) continue;
        int col = k & 1, x0 = col ? 124 : 10, x1 = col ? 230 : 117;
        con_card(ID_CON + i, i - 1, x0, y, x1, y + 62);
        if (col) y += 69;
        ++k;
    }
    if (k & 1) y += 69;
    if (disk_diag[0]) { if (drawing) text_c(&F10, 120, y + 2, disk_diag, GREY, 0); y += 20; }
    if (disk_probe[0]) {
        if (drawing) text(&F13B, 10, y + 4, "Disk report - send a photo", 0xffffff, 0);
        y += 22;
        const char *l = disk_probe;
        while (*l) {
            char line[48]; unsigned n = 0;
            while (l[n] && l[n] != '\n' && n < sizeof line - 1) { line[n] = l[n]; ++n; }
            line[n] = 0;
            if (drawing) text(&F13B, 10, y + 2, line, 0xffffff, 0);
            y += 18;
            l += n; while (*l && *l != '\n') ++l; if (*l) ++l;
        }
        y += 6;
    }
    if (drawing) text_c(&F10, 120, y + 2, ARCADE_TEST_TAG, GREY, 0);
    y += 18;
    content_h[S_HOME] = y + s + 4 - 44;
    noclip();
    if (drawing) fill(0, 0, UW, 44, BG);
    clip(0, 0, UW, 44);
    title(10, 22, &F24B, "Arcade", 0xffffff);
    round_btn(ID_GEAR, 200, 7, GROUP, &ic_gear, LIGHTGREY);
    noclip();
}

static void list_screen(void) {
    int s = scroll[S_LIST], y = 80 - s;
    clip(0, 76, UW, UH);
    int total = 0; for (int r = 0; r < norder; ++r) total += row_h(order[r]);
    if (norder && drawing) rrect(10, y, 230, y + total, 13, GROUP);
    for (int r = 0; r < norder; ++r) {
        game_row(ID_GAME + order[r], order[r], y, r == 0, r == norder - 1);
        y += row_h(order[r]);
    }
    if (norder) y += 10;
    if (!norder && drawing) {
        const char *a = sv.sort == 2 ? "No favourites" : "No games";
        const char *b = sv.sort == 2 ? "" : "Add games, then Rescan";
        text_c(&F13B, 120, y + 40, a, 0xffffff, 0);
        text_c(&F11, 120, y + 60, b, GREY, 0);
        if (disk_diag[0]) { text_c(&F10, 120, y + 80, disk_diag, GREY, 0); y += 20; }
        y += 90;
    }
    content_h[S_LIST] = y + s + 4 - 80;
    noclip();
    if (drawing) fill(0, 0, UW, 76, BG);
    clip(0, 0, UW, 76);
    round_btn(ID_BACK, 10, 7, 0x2e2e30, &ic_back, 0xffffff);
    const char *name = list_con >= 0 ? cons[list_con].name : "All games";
    int tx = 48;
    if (list_con >= 0) {   /* the console once, beside its name (the rows are text only) */
        const con_t *c = &cons[list_con];
        if (drawing) {
            rrect(48, 7, 78, 37, 8, c->bg);
            const ar_art *a = sil_thumb[c->sil];
            sil(a, 63 - a->w / 2, 22 - a->h / 2);
        }
        tx = 86;
    }
    title(tx, 22, &F21B, name, 0xffffff);
    if (drawing) {
        char n[24]; count_text(list_con >= 0 ? con_count[list_con] : ngames, "game", "games", n);
        text(&F11, tx + text_w(&F21B, name, 0) + 8, 17, n, GREY, 0);
    }
    static const char *const chips[3] = {"A\x04Z", "Recent", "Favourites"};
    int x = 10;
    for (int i = 0; i < 3; ++i) {
        int w = text_w(&F11B, chips[i], 0) + 22;
        int on = box(ID_CHIP + i, i ? x - 3 : 0, 40, i == 2 ? UW : x + w + 3, 76);
        if (drawing) {
            int sel = sv.sort == i;
            rrect(x, 46, x + w, 70, 12, pressed(sel ? 0xffffff : GROUP, on));
            text(&F11B, x + 11, 51, chips[i], sel ? 0x000000 : LIGHTGREY, 0);
        }
        x += w + 6;
    }
    noclip();
}

/* grouped rows: icon square, label, then a control on the right */
static int gy, gx0 = 10, gx1 = 230, grow, grows, gpad0, gpad1, rhy0, rhy1;
/* pad0/pad1: how far the first / last row's hit reaches above / below the group */
static void group_begin(int y, int rows, int pad0, int pad1) {
    gy = y; grow = 0; grows = rows; gpad0 = pad0; gpad1 = pad1;
    if (drawing) rrect(gx0, y, gx1, y + rows * 40, 13, GROUP);
}
static int row(int id, const ar_art *ic, uint32_t icol, const char *lab, uint32_t lcol) {
    int y0 = gy + grow * 40, y1 = y0 + 40;
    rhy0 = y0 - (grow ? 0 : gpad0); rhy1 = y1 + (grow == grows - 1 ? gpad1 : 0);
    int on = box(id, 0, rhy0, UW, rhy1);
    if (drawing) {
        if (on) { fill(gx0, y0 + (grow ? 0 : 6), gx1, y1, 0x26262a); if (!grow) rrect(gx0, y0, gx1, y0 + 12, 6, 0x26262a); }
        if (grow) fill(gx0 + 43, y0, gx1, y0 + 1, DIVIDER);
        rrect(gx0 + 10, y0 + 8, gx0 + 34, y0 + 32, 7, icol);
        icon(ic, gx0 + 22 - ic->w / 2, y0 + 20 - ic->h / 2, 0xffffff);
        const char *nl = strchr(lab, '\n');   /* "a\nb": two lines */
        if (!nl) text(&F13, gx0 + 43, y0 + 20 - F13.h / 2, lab, lcol, 0);
        else {
            char a[32]; size_t k = (size_t)(nl - lab) < 31 ? (size_t)(nl - lab) : 31; memcpy(a, lab, k); a[k] = 0;
            text(&F13, gx0 + 43, y0 + 5, a, lcol, 0);
            text(&F13, gx0 + 43, y0 + 19, nl + 1, lcol, 0);
        }
    }
    ++grow;
    return y0;
}
static void row_value(int y0, const char *v, uint32_t c) {
    if (!drawing) return;
    int x = gx1 - 10 - text_w(&F12, "\x03", 0);
    text(&F12, x, y0 + 20 - F12.h / 2, "\x03", GREY, 0);
    text_r(&F12, x - 4, y0 + 20 - F12.h / 2, v, c, 0);
}
static void row_toggle(int y0, int on) {
    if (!drawing) return;
    int x1 = gx1 - 10, x0 = x1 - 36, y = y0 + 9;
    rrect(x0, y, x1, y + 22, 11, on ? GREEN : 0x39393d);
    disc(on ? x1 - 11 : x0 + 11, y + 11, 9, 0xffffff);
}
/* segmented control; `sel` the chosen one, `strong` 0 when it only shows the default */
static void row_seg(int idbase, int y0, const char *const *opt, int n, int sel, int strong) {
    int w[3], tw = 4;
    for (int i = 0; i < n; ++i) { w[i] = text_w(&F10B, opt[i], 0) + 14; tw += w[i]; }
    int x = gx1 - 10 - tw, y = y0 + 8;
    if (drawing) rrect(x, y, x + tw, y + 24, 8, BG);
    x += 2;
    for (int i = 0; i < n; ++i) {
        int on = box(idbase + i, i ? x : x - 6, rhy0, i == n - 1 ? UW : x + w[i], rhy1);
        if (drawing) {
            if (i == sel) rrect(x, y + 2, x + w[i], y + 22, 6, pressed(strong ? 0x3a3a3e : 0x2a2a2e, on));
            else if (on) rrect(x, y + 2, x + w[i], y + 22, 6, 0x222226);
            text(&F10B, x + 7, y + 12 - F10B.h / 2, opt[i], i == sel ? (strong ? 0xffffff : LIGHTGREY) : GREY, 0);
        }
        x += w[i];
    }
}

/* Screen orientation: the label (two lines when it does not fit beside the control), then a
   segmented control of two phone outlines, landscape and portrait, the size the Wide | Tall
   words had. Segment taps choose; the rest of the row switches. */
static void phone(int cx, int cy, int tall, uint32_t c, uint32_t bg) {
    int w = tall ? 10 : 16, h = tall ? 16 : 10, x0 = cx - w / 2, y0 = cy - h / 2;
    rrect(x0, y0, x0 + w, y0 + h, 3, c);
    rrect(x0 + 1, y0 + 1, x0 + w - 1, y0 + h - 1, 2, bg);
    if (tall) fill(cx - 2, y0 + 2, cx + 2, y0 + 3, c); else fill(x0 + w - 3, cy - 2, x0 + w - 2, cy + 2, c);
}
static int orient_x(void) { return gx1 - 10 - (text_w(&F10B, "Wide", 0) + 14) - (text_w(&F10B, "Tall", 0) + 14) - 4; }
static int orient_row(int id, uint32_t icol) {
    int one = gx0 + 43 + text_w(&F13, "Screen orientation", 0) + 8 <= orient_x();
    return row(id, &ic_screen, icol, one ? "Screen orientation" : "Screen\norientation", 0xffffff);
}
static void row_orient(int idbase, int y0, int sel, int strong) {
    int w[2] = {text_w(&F10B, "Wide", 0) + 14, text_w(&F10B, "Tall", 0) + 14}, tw = 4 + w[0] + w[1];
    int x = gx1 - 10 - tw, y = y0 + 8;
    if (drawing) rrect(x, y, x + tw, y + 24, 8, BG);
    x += 2;
    for (int i = 0; i < 2; ++i) {
        int on = box(idbase + i, i ? x : x - 6, rhy0, i ? UW : x + w[i], rhy1);
        if (drawing) {
            uint32_t bg = BG;
            if (i == sel) rrect(x, y + 2, x + w[i], y + 22, 6, bg = pressed(strong ? 0x3a3a3e : 0x2a2a2e, on));
            else if (on) rrect(x, y + 2, x + w[i], y + 22, 6, bg = 0x222226);
            phone(x + w[i] / 2, y + 12, i, i == sel ? (strong ? 0xffffff : LIGHTGREY) : GREY, bg);
        }
        x += w[i];
    }
}

enum { R_SPEED, R_SCREEN, R_TILT, R_SOUND, R_FPS, R_DEBUG, R_RESCAN, R_CTRL, R_RESET };
static void settings_screen(void) {
    int s = scroll[S_SETTINGS], y = 52 - s;
    clip(0, 44, UW, UH);
    label(y, "EVERY GAME"); y += 18;
    group_begin(y, 4, 26, 17);   /* from the header down; half the gap to INFO */
    int r = row(ID_ROW + R_SPEED, &ic_bolt, 0xff9f0a, "Speed", 0xffffff);
    row_seg(ID_SEG + 0, r, speed_name, 3, sv.speed, 1);
    r = orient_row(ID_ROW + R_SCREEN, 0x0a84ff);
    row_orient(ID_SEG + 4, r, sv.screen, 1);
    r = row(ID_ROW + R_TILT, &ic_tilt, 0x5e5ce6, "Tilt steering", 0xffffff);
    row_value(r, tilt_name[sv.tilt], GREY);
    r = row(ID_ROW + R_SOUND, &ic_note, 0xff375f, "Sound", 0xffffff);
    row_toggle(r, sv.sound);
    y += 160 + 16;
    label(y, "INFO"); y += 18;
    group_begin(y, 3, 17, 8);
    r = row(ID_ROW + R_FPS, &ic_hash, GREEN, "FPS stats", 0xffffff);
    row_toggle(r, sv.fps);
    r = row(ID_ROW + R_DEBUG, &ic_info, GREY, "Debug info", 0xffffff);
    row_toggle(r, sv.debug);
    r = row(ID_ROW + R_RESCAN, &ic_rescan, 0x64d2ff, "Rescan games", 0xffffff);
    char n[12]; count_text(ngames, "", "", n); n[strlen(n) - 1] = 0;
    row_value(r, n, GREY);
    y += 120 + 8;
    if (save_state <= 0) { if (drawing) text(&F10, 14, y, "Settings not saved: settings.bin missing", FOOT, 0); y += 18; }
    if (ro_mount) { if (drawing) text(&F10, 14, y, "Saving off until you restart the iPod", FOOT, 0); y += 18; }
    if (drawing) text(&F10, 14, y, "Arcade " ARCADE_VERSION " by " ARCADE_AUTHOR, FOOT, 0);
    y += 18;
    content_h[S_SETTINGS] = y + s - 44;
    noclip();
    if (drawing) fill(0, 0, UW, 44, BG);
    clip(0, 0, UW, 44);
    round_btn(ID_BACK, 10, 7, 0x2e2e30, &ic_back, 0xffffff);
    title(48, 22, &F21B, "Settings", 0xffffff);
    noclip();
}

static void game_screen(void) {
    const game_t *g = &games[game_sel]; const con_t *c = &cons[g->con];
    int s = scroll[S_GAME], y = -s, H0 = 140;
    /* header */
    if (drawing && y + H0 > 0) {
        clip(0, 0, UW, y + H0);
        fill(0, y, UW, y + H0, c->bg);
        const ar_art *a = sil_hero[c->sil];
        sil(a, 120 - a->w / 2, y + 44 - a->h / 2);
        uint32_t dim = mix(c->fg, c->bg, 170);
        text(&F9B, 12, y + H0 - 12 - 3 * 21 - 14, "", dim, 1);
        char lines[3][64];
        int n = wrap(&F19B, g->name, 216, 3, lines);
        int ty = y + H0 - 12 - n * 21;
        text(&F9B, 12, ty - 15, c->upper, dim, 1);
        for (int i = 0; i < n; ++i) text(&F19B, 12, ty + i * 21, lines[i], c->fg, 0);
        noclip();
    }
    uint32_t bb = light(c->bg) ? mix(0x000000, c->bg, 30) : mix(0xffffff, c->bg, 36);
    round_btn(ID_BACK, 10, y + 10, bb, &ic_back, c->fg);
    int fav = fav_of(g);
    round_btn(ID_FAV, 200, y + 10, bb, fav ? &ic_heart : &ic_heart_o, fav ? 0xff375f : c->fg);
    y += H0 + 10;
    label(y, "THIS GAME"); y += 18;
    int ps1 = g->con == C_PS1, any = 0;
    for (int i = 0; i < NOV; ++i) if (ov(g, i) >= 0) any = 1;
    int rows = 4 + ps1 + any;
    group_begin(y, rows, 18, 6);   /* the THIS GAME label; half the gap to Play */
    char v[48];
    int r = row(ID_ROW + R_SPEED, &ic_bolt, 0xff9f0a, "Speed", 0xffffff);
    if (ov(g, OV_SPEED) >= 0) row_value(r, speed_name[eff(g, OV_SPEED)], 0xffffff);
    else { strcpy(v, "Default \x01 "); strcat(v, speed_name[sv.speed]); row_value(r, v, GREY); }
    r = orient_row(ID_ROW + R_SCREEN, 0x0a84ff);
    row_orient(ID_SEG + 4, r, eff(g, OV_SCREEN), ov(g, OV_SCREEN) >= 0);
    r = row(ID_ROW + R_TILT, &ic_tilt, 0x5e5ce6, "Tilt steering", 0xffffff);
    if (ov(g, OV_TILT) >= 0) row_value(r, tilt_name[eff(g, OV_TILT)], 0xffffff);
    else { strcpy(v, "Default \x01 "); strcat(v, tilt_name[eff(g, OV_TILT)]); row_value(r, v, GREY); }
    r = row(ID_ROW + R_FPS, &ic_hash, GREEN, "FPS stats", 0xffffff);
    if (ov(g, OV_FPS) >= 0) row_value(r, eff(g, OV_FPS) ? "On" : "Off", 0xffffff);
    else row_value(r, sv.fps ? "Default \x01 On" : "Default \x01 Off", GREY);
    if (ps1) {
        r = row(ID_ROW + R_CTRL, &ic_pad, 0x3a3a3e, "Controller", 0xffffff);
        row_value(r, ctrl_name[eff(g, OV_CTRL)], ov(g, OV_CTRL) >= 0 ? 0xffffff : GREY);
    }
    if (any) {
        r = row(ID_ROW + R_RESET, &ic_reset, 0xff453a, "Reset to defaults", 0xff453a);
    }
    y += rows * 40 + 12;
    int on = box(ID_PLAY, 0, y - 6, UW, y + 44 + 14);
    if (drawing) {
        rrect(10, y, 230, y + 44, 22, pressed(0xffffff, on));
        int w = 14 + 7 + text_w(&F15B, "Play", 0), x = 120 - w / 2;
        icon(&ic_play14, x, y + 14, 0x000000);
        text(&F15B, x + 21, y + 22 - F15B.h / 2, "Play", 0x000000, 0);
    }
    y += 44 + 14;
    content_h[S_GAME] = y + s;
}

static void layout(void) {
    switch (screen) {
    case S_HOME: home(); break;
    case S_LIST: list_screen(); break;
    case S_SETTINGS: settings_screen(); break;
    case S_GAME: game_screen(); break;
    }
}
static int top_of(int scr) { return scr == S_HOME || scr == S_SETTINGS ? 44 : scr == S_LIST ? 76 : 0; }
static int max_scroll(void) { int m = content_h[screen] - (UH - top_of(screen)); return m > 0 ? m : 0; }
static int hit(int x, int y) { drawing = 0; hit_x = x; hit_y = y; hit_id = -1; noclip(); layout(); noclip(); return hit_id; }

static void present(void) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
    fb = A->lcd_back();
    drawing = 1; noclip();
    fill(0, 0, UW, UH, BG);
    layout();
    noclip();
    if (toast[0] && (int32_t)(toast_until - A->usec()) > 0) {
        int w = text_w(&F11B, toast, 0) + 28; if (w > 228) w = 228;
        rrect(120 - w / 2, UH - 52, 120 + w / 2, UH - 20, 16, 0x2c2c30);
        clip(120 - w / 2 + 10, 0, 120 + w / 2 - 10, UH);
        text_c(&F11B, 120, UH - 36 - F11B.h / 2, toast, 0xffffff, 0);
        noclip();
    } else toast[0] = 0;
#ifdef ARCADE_TOUCHDBG
    { char t[48]; int k = 0; int v[4] = {dbg_n, dbg_x, dbg_y, dbg_hot};
      for (int i = 0; i < 4; ++i) { int n = v[i] < 0 ? -v[i] : v[i]; char b[12]; int m = 0; do { b[m++] = (char)('0' + n % 10); n /= 10; } while (n);
        if (v[i] < 0) t[k++] = '-'; while (m) t[k++] = b[--m]; t[k++] = ' '; }
      t[k] = 0; fill(0, 410, 240, 432, 0x800000); text(&F12B, 4, 413, t, 0xffffff, 0); }
#endif
    if (A->dcache_clean) A->dcache_clean();
    A->lcd_present();
    A->lcd_service();
}

/* the start screen (arcade-mock/v2/loading.html #a): the app's tile, "Arcade", what was found
 * so far, the bar. The kernel showed this background and bar up to 50 % while loading Arcade. */
/* the kernel's pbar() (NanoOS main.c) pixel for pixel, so the bar does not change shape when the
 * kernel takes over (a launch) or hands back (the start screen): x 40..199, 5 rows, the first
 * and last row one pixel shorter at each end */
static void bar(int y, int pct, uint32_t track, uint32_t fillc) {
    int w = 160 * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100;
    for (int r = 0; r < 5; ++r) {
        int in = r == 0 || r == 4, xf = 40 + w - in;
        if (xf < 40 + in) xf = 40 + in;
        if (xf > 200 - in) xf = 200 - in;
        fill(40 + in, y + r, xf, y + r + 1, fillc);
        fill(xf, y + r, 200 - in, y + r + 1, track);
    }
}
static void start_screen(int pct) {
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
    fb = A->lcd_back(); noclip();
    fill(0, 0, UW, UH, BG);
    start_art();   /* the same picture the launcher and the kernel showed (tools/mksplash.c) */
    int nc = 0; for (int i = 0; i < NCON; ++i) nc += con_count[i] > 0;
    if (nc) {   /* what was found so far; nothing until the first game, so no "0 games" */
        char t1[24], t2[24], s[56];
        count_text(nc, "console", "consoles", t1); count_text(ngames, "game", "games", t2);
        strcpy(s, t1); strcat(s, " \x01 "); strcat(s, t2);
        text_c(&F11, 120, 228 + 16 + 34, s, GREY, 0);
    }
    bar(START_BAR_Y, pct, 0x353537, 0xffffff);
    text_c(&F10, 120, UH - 22, "by " ARCADE_AUTHOR, GREY, 0);
    if (A->dcache_clean) A->dcache_clean();
    A->lcd_present(); A->lcd_service();
#ifdef ARCADE_EMU_SCRIPT
    for (uint32_t t0 = A->usec(); A->usec() - t0 < 150000u;) A->lcd_service();   /* to see it in tests */
#endif
}
static void scan_all(void) {
    ngames = 0; memset(con_count, 0, sizeof con_count);
    scan_ok = scan_bad = scan_rc = 0;
    for (int i = 0; i < NCON; ++i) {
        start_screen(50 + 50 * i / NCON);
        scan_step(i);
    }
    start_screen(100);
    find_hero();
}

/* a game's loading screen (loading.html #b), painted before Arcade returns; the kernel draws
 * the bar at LD_BAR_Y as it loads the core (struct ngame_launch ld_*) */
#define LD_BAR_Y 350
static void launch_paint(const game_t *g, int sp, uint32_t track, uint32_t fillc) {
    const con_t *c = &cons[g->con];
    int lt = light(c->bg);
    uint32_t fg = lt ? 0x1c1c20 : 0xffffff, dim = lt ? 0x55565e : mix(0xffffff, c->bg, 170), foot = lt ? 0x7a7b83 : mix(0xffffff, c->bg, 130);
    fb = A->lcd_back(); noclip();
    fill(0, 0, UW, UH, c->bg);
    const ar_art *a = sil_big[c->sil];
    sil(a, 120 - a->w / 2, 165 - a->h / 2);
    char lines[3][64];
    int n = wrap(&F22B, g->name, 196, 3, lines);
    int ty = 258 + 12 + 6 + 4;
    text_c(&F10B, 120, 258, c->upper, dim, 1);
    for (int i = 0; i < n; ++i) text_c(&F22B, 120, ty - 4 + i * 24, lines[i], fg, 0);
    bar(LD_BAR_Y, 12, track, fillc);
    /* no speed here: the kernel may fall back to STOCK after this is painted */
    (void)sp;
    text_c(&F10, 120, 366 - 2, "Loading\x05", dim, 0);
    (void)foot;
    if (A->dcache_clean) A->dcache_clean();
}
static void launch_screen(const game_t *g, int sp) {
    uint32_t bg = cons[g->con].bg;
    int lt = light(bg);
    uint32_t track = lt ? mix(0x000000, bg, 31) : mix(0xffffff, bg, 46), fillc = lt ? 0x1c1c20 : 0xffffff;
    uint32_t t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 100000u) A->lcd_service();
    launch_paint(g, sp, track, fillc);
    A->lcd_present();
    /* the kernel draws alternately into both panel buffers: paint the other one too */
    t = A->usec();
    while (!A->lcd_ready() && A->usec() - t < 200000u) A->lcd_service();
    for (t = A->usec(); A->usec() - t < 40000u;) A->lcd_service();
    launch_paint(g, sp, track, fillc);
#ifdef ARCADE_EMU_SCRIPT
    for (t = A->usec(); A->usec() - t < 800000u;) A->lcd_service();   /* to see it in tests */
#endif
    L->ld_y = LD_BAR_Y; L->ld_bg = bg; L->ld_track = track; L->ld_fill = fillc;
}

/* ---------- actions ---------- */
static void go(int scr) { screen = scr; hot_id = -1; }
static void open_game(int gi, int back) { game_sel = gi; game_back = back; scroll[S_GAME] = 0; go(S_GAME); }
static int launch_now(int gi) {
    const game_t *g = &games[gi]; const con_t *c = &cons[g->con];
    if (!L) { say("Kernel too old"); return 0; }
    rec_t *r = rec_of(g, 1);
    L->fe[0] = r->seq; L->fe[1] = sv.seq;   /* restored if the launch fails (returned) */
    r->seq = ++sv.seq; changed();
    save_flush();
    memset(L->next, 0, sizeof L->next); memset(L->back, 0, sizeof L->back);
    strcpy(L->next, ARCADE_DIR "/"); strcat(L->next, c->core); strcat(L->next, "/game.bin");
    strcpy(L->back, ARCADE_DIR "/game.bin");
    L->profile = speed_profile[eff(g, OV_SPEED)];
    L->kflags = sv.debug ? NGAME_KF_DEBUG : 0;
    memset(L->title, 0, sizeof L->title);
    size_t k = strlen(g->name); if (k > sizeof L->title - 1) k = sizeof L->title - 1;
    memcpy(L->title, g->name, k);
    memset(L->content, 0, sizeof L->content);
    memcpy(L->content, g->path, strlen(g->path) + 1);
    memset(L->opts, 0, sizeof L->opts);
    L->opts[NGAME_OPT_SCREEN] = (uint32_t)eff(g, OV_SCREEN);
    L->opts[NGAME_OPT_FPS] = (uint32_t)eff(g, OV_FPS);
    L->opts[NGAME_OPT_TILT] = (uint32_t)eff(g, OV_TILT);
    L->opts[NGAME_OPT_SOUND] = sv.sound;
    L->opts[NGAME_OPT_DEBUG] = sv.debug;
    L->opts[NGAME_OPT_CONTROLLER] = (uint32_t)eff(g, OV_CTRL);
    L->exit = 0; L->status = 0;
    launch_screen(g, eff(g, OV_SPEED));
    return 1;
}
static void set_ov(const game_t *g, int i, int v) { rec_t *r = rec_of(g, 1); r->ov[i] = (int8_t)v; changed(); }
/* Default -> each value -> Default */
static void cycle_ov(const game_t *g, int i, int n) {
    int o = ov(g, i);
    set_ov(g, i, o + 1 >= n ? -1 : o + 1);
}
/* Disk diagnostic, shown whatever Debug info says (it is an error, not a status screen):
 * a failed mount ("Disk: mount rc R st S/D p P k K g BxP") or a mounted disk with no games
 * ("Disk: 0 games L ok/bad rc R p P k K g BxP"). ok/bad: console folders listed / missing;
 * P: partition rc; K: 1 = the kernel's volume handoff was offered; g: NAND geometry. */
static char *put_i(char *p, int32_t v) {
    char t[12]; int n = 0; uint32_t u = v < 0 ? (uint32_t)-v : (uint32_t)v;
    if (v < 0) *p++ = '-';
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) *p++ = t[--n];
    *p = 0; return p;
}
static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
/* No games: what /Data and each console folder hold, so a photo shows where the files went.
 * Lines short enough for the screen (long names keep their start and extension). */
#define LIST_LINES 6
struct dir_list { char line[LIST_LINES][34]; unsigned n; };
static int list_entry(void *arg, const char *name, int is_dir) {
    struct dir_list *d = (struct dir_list *)arg;
    if (name[0] == '.') return 0;
    char t[240];
    display_name(t, name, strlen(name), sizeof t - 1);
    if (is_dir) strcat(t, "/");
    for (unsigned i = 0; i < d->n && i < LIST_LINES; ++i)   /* NanoEmu lists a folder once per file */
        if (!strcmp(d->line[i] + 1, t)) return 0;
    if (d->n < LIST_LINES) {
        size_t k = strlen(t);
        char *o = d->line[d->n];
        *o++ = ' ';
        if (k < 30) memcpy(o, t, k + 1);
        else { memcpy(o, t, 18); o[18] = '\x05'; memcpy(o + 19, t + k - 10, 11); }
    }
    ++d->n;
    return 0;
}
static char *report_dir(char *p, char *end, const char *dir) {
    static struct dir_list d;
    memset(&d, 0, sizeof d);
    int rc = nano_fs_list(dir, list_entry, &d);
    if (rc && strcmp(dir, "/Data")) return p;   /* a console folder that is not there */
    if (end - p < 48 + LIST_LINES * 34 + 16) return p;
    p = put_s(p, dir + 1);
    if (rc) return put_s(p, ": not found\n");
    p = put_s(p, d.n ? ":\n" : ": empty\n");
    for (unsigned i = 0; i < d.n && i < LIST_LINES; ++i) { p = put_s(p, d.line[i]); p = put_s(p, "\n"); }
    if (d.n > LIST_LINES) { p = put_s(p, " +"); p = put_i(p, (int32_t)(d.n - LIST_LINES)); p = put_s(p, " more\n"); }
    return p;
}
static void folder_report(void) {
    static const char *const dirs[] = {"/Data", "/Data/GameBoy", "/Data/Advance", "/Data/Genesis", "/Data/NES",
        "/Data/SNES", "/Data/MasterSystem", "/Data/GameGear",
#ifndef ARCADE_HIDE_EXPERIMENTAL
        "/Data/PS1", "/Data/N64",
#endif
    };
    char *p = disk_probe;
    for (unsigned i = 0; i < sizeof dirs / sizeof dirs[0]; ++i) p = report_dir(p, disk_probe + sizeof disk_probe, dirs[i]);
}
static void disk_check(void) {
    disk_diag[0] = 0; disk_probe[0] = 0;
    if (!mount_rc && !ngames) folder_report();
#ifndef NANO_EMU_FILES_ADDR
    if (mount_rc || !ngames) {
        size_t k = strlen(disk_probe);
        nano_fs_probe_text(disk_probe + k, (uint32_t)(sizeof disk_probe - k));
    }
#endif
    if (!mount_rc && ngames) return;
    uint32_t d[12]; memset(d, 0, sizeof d);
#ifndef NANO_EMU_FILES_ADDR
    nano_fs_diag(d);
#endif
    char *p = put_s(disk_diag, "Disk: ");
    if (mount_rc) {
        p = put_s(p, "mount rc "); p = put_i(p, mount_rc);
        p = put_s(p, " st "); p = put_i(p, (int32_t)d[1]); p = put_s(p, "/"); p = put_i(p, (int32_t)d[2]);
    } else {
        p = put_s(p, "0 games L "); p = put_i(p, scan_ok); p = put_s(p, "/"); p = put_i(p, scan_bad);
        p = put_s(p, " rc "); p = put_i(p, scan_rc);
    }
    p = put_s(p, " p "); p = put_i(p, (int32_t)d[7]);
    int k = NGAME_API_TABLE(A) >= 25 && A->nand_volume_handoff && A->nand_volume_handoff();
    p = put_s(p, " k "); p = put_i(p, k);
    if (A->nand_info) { p = put_s(p, " g "); p = put_i(p, (int32_t)A->nand_info->blocks); p = put_s(p, "x"); p = put_i(p, (int32_t)A->nand_info->pages); }
}
static void say_long(const char *s) { say(s); toast_until = A->usec() + 12000000u; }
static void rescan(void) {
    char keep[256] = "";
    if (mount_rc) {   /* the start-up mount failed: try the disk again */
        mount_rc = nano_fs_mount();
        ro_mount = !mount_rc && nano_fs_read_only();
    }
    if (game_sel >= 0) strcpy(keep, games[game_sel].path);
    scan_all();
    game_sel = keep[0] ? find_game(keep) : -1;
    if (screen == S_GAME && game_sel < 0) go(S_HOME);
    build_list();
    char t[40]; count_text(ngames, "game", "games", t); say(t);
    disk_check();
    if (disk_diag[0]) say_long(mount_rc ? "Disk not readable" : "No games");
}
/* returns 1 to start the chosen game (Arcade exits) */
static int act(int id) {
    if (id == ID_GEAR) { scroll[S_SETTINGS] = 0; go(S_SETTINGS); return 0; }
    if (id == ID_BACK) {
        if (screen == S_GAME) { save_flush(); go(game_back); if (game_back == S_LIST) build_list(); }
        else { save_flush(); go(screen == S_SETTINGS && list_con != -2 && game_back == S_LIST && 0 ? S_LIST : S_HOME); }
        find_hero();
        return 0;
    }
    if (id == ID_HERO && hero >= 0) return launch_now(hero);
    if (id >= ID_CHIP && id < ID_CHIP + 3) { sv.sort = (uint8_t)(id - ID_CHIP); changed(); build_list(); scroll[S_LIST] = 0; return 0; }
    if (id >= ID_CON && id <= ID_CON + NCON) { list_con = id - ID_CON - 1; build_list(); scroll[S_LIST] = 0; go(S_LIST); return 0; }
    if (id >= ID_GAME && id < ID_GAME + MAXGAMES) return launch_now(id - ID_GAME);
    if (id == ID_PLAY) { save_flush(); return launch_now(game_sel); }
    if (id == ID_FAV) { rec_t *r = rec_of(&games[game_sel], 1); r->fav ^= 1; changed(); return 0; }
    if (screen == S_SETTINGS) {
        if (id >= ID_SEG && id < ID_SEG + 3) { sv.speed = (uint8_t)(id - ID_SEG); changed(); }
        else if (id >= ID_SEG + 4 && id < ID_SEG + 6) { sv.screen = (uint8_t)(id - ID_SEG - 4); changed(); }
        else if (id == ID_ROW + R_TILT) { sv.tilt = (uint8_t)((sv.tilt + 1) % 3); changed(); }
        else if (id == ID_ROW + R_SOUND) { sv.sound ^= 1; changed(); }
        else if (id == ID_ROW + R_FPS) { sv.fps ^= 1; changed(); }
        else if (id == ID_ROW + R_DEBUG) { sv.debug ^= 1; changed(); }
        else if (id == ID_ROW + R_RESCAN) rescan();
        else if (id == ID_ROW + R_SPEED) { sv.speed = (uint8_t)((sv.speed + 1) % 3); changed(); }
        else if (id == ID_ROW + R_SCREEN) { sv.screen ^= 1; changed(); }
        return 0;
    }
    if (screen == S_GAME) {
        const game_t *g = &games[game_sel];
        if (id == ID_ROW + R_SPEED) cycle_ov(g, OV_SPEED, 3);
        else if (id >= ID_SEG + 4 && id < ID_SEG + 6) { int v = id - ID_SEG - 4; set_ov(g, OV_SCREEN, v == sv.screen ? -1 : v); }
        else if (id == ID_ROW + R_SCREEN) { int v = !eff(g, OV_SCREEN); set_ov(g, OV_SCREEN, v == sv.screen ? -1 : v); }
        else if (id == ID_ROW + R_TILT) {
            int o = ov(g, OV_TILT), n = can_analogue(g, eff(g, OV_CTRL)) ? 3 : 2;
            set_ov(g, OV_TILT, o + 1 >= n ? -1 : o + 1);
        }
        else if (id == ID_ROW + R_FPS) cycle_ov(g, OV_FPS, 2);
        else if (id == ID_ROW + R_CTRL) {
            int v = !eff(g, OV_CTRL);
            set_ov(g, OV_CTRL, v ? 1 : -1);
            if (!v && ov(g, OV_TILT) == 2) set_ov(g, OV_TILT, 1);
        }
        else if (id == ID_ROW + R_RESET) { rec_t *r = rec_of(g, 1); for (int i = 0; i < NOV; ++i) r->ov[i] = -1; changed(); say("Defaults"); }
    }
    return 0;
}
static int holdable(int id) { return id == ID_HERO || (id >= ID_GAME && id < ID_GAME + MAXGAMES); }
static void hold(int id) {
    int gi = id == ID_HERO ? hero : id - ID_GAME;
    if (gi >= 0) open_game(gi, screen);
}

/* ---------- touch: landscape logical -> portrait ---------- */
#ifdef ARCADE_EMU_SCRIPT
/* NanoEmu test builds only: booted without RetailOS, the emulated touch controller is not set
 * up, so a test plays touches from ARCADE_DIR/emu-script.txt: lines
 * "seq ms x y hold_ms [dy]" (seq = the launch block's run count when Arcade started). */
static int sc_ev[64][6], sc_n;
static uint32_t sc_t0;
static void script_load(void) {
    static char b[4096];
    nano_file_t *f = nano_fs_open(ARCADE_DIR "/emu-script.txt");
    if (!f) return;
    int n = nano_fs_pread(f, 0, b, sizeof b - 1); nano_fs_close(f);
    if (n <= 0) return;
    b[n] = 0;
    unsigned seq = L ? L->seq : 1;
    for (char *p = b; *p && sc_n < 64;) {
        int v[6] = {0, 0, 0, 0, 0, 0}, k = 0;
        while (*p && *p != '\n' && k < 6) {
            while (*p == ' ') ++p;
            int neg = *p == '-'; if (neg) ++p;
            if (*p < '0' || *p > '9') break;
            int x = 0; while (*p >= '0' && *p <= '9') x = x * 10 + *p++ - '0';
            v[k++] = neg ? -x : x;
        }
        while (*p && *p != '\n') ++p;
        if (*p) ++p;
        if (k >= 5 && (unsigned)v[0] == seq) { memcpy(sc_ev[sc_n++], v, sizeof v); }
    }
    sc_t0 = A->usec();
}
static int script_finger(int *x, int *y) {
    uint32_t ms = (A->usec() - sc_t0) / 1000u;
    for (int i = 0; i < sc_n; ++i) {
        int *e = sc_ev[i];
        if (ms >= (uint32_t)e[1] && ms < (uint32_t)(e[1] + e[4])) {
            *x = e[2]; *y = e[3] + (int)((long)e[5] * (long)(ms - (uint32_t)e[1]) / (e[4] > 1 ? e[4] - 1 : 1));
            return 1;
        }
    }
    return 0;
}
#endif
static int finger(int *x, int *y) {
#ifdef ARCADE_EMU_SCRIPT
    if (sc_n) { int r = script_finger(x, y);
#ifdef ARCADE_TOUCHDBG
        if (r) { dbg_n++; dbg_x = *x; dbg_y = *y; }
#endif
        return r; }
#endif
    A->touch_poll();
    int lx, ly;
    if (NGAME_API_TABLE(A) >= 27 && A->touch_contacts) {
        struct ngame_touch_contact c[5];
        if (A->touch_contacts(c, 5) <= 0) return 0;
        lx = c[0].x; ly = c[0].y;
    } else if (A->touch->state == 3u || A->touch->state == 4u) { lx = A->touch->x; ly = A->touch->y; }
    else return 0;
    *x = UW - 1 - ly; *y = lx;
#ifdef ARCADE_TOUCHDBG
    dbg_n++; dbg_x = *x; dbg_y = *y;
#endif
    return 1;
}

/* back from a game: what it reported, and what was switched in its pause menu */
static void returned(void) {
    if (!L || !L->content[0]) return;
    int gi = find_game(L->content);
    uint32_t ex = (uint32_t)L->exit;
    if (gi >= 0 && ex != NGAME_EXIT_NOTFOUND && ex != NGAME_EXIT_NOLOAD) {
        const game_t *g = &games[gi];
        if (L->opts[NGAME_OPT_SCREEN] != (uint32_t)eff(g, OV_SCREEN)) set_ov(g, OV_SCREEN, (int)(L->opts[NGAME_OPT_SCREEN] != 0) == sv.screen ? -1 : (int)(L->opts[NGAME_OPT_SCREEN] != 0));
        if (L->opts[NGAME_OPT_FPS] != (uint32_t)eff(g, OV_FPS)) set_ov(g, OV_FPS, (int)(L->opts[NGAME_OPT_FPS] != 0));
        uint32_t t = L->opts[NGAME_OPT_TILT];
        if (t <= 2 && t != (uint32_t)eff(g, OV_TILT)) set_ov(g, OV_TILT, (int)t);
        if (L->opts[NGAME_OPT_DEBUG] != sv.debug) { sv.debug = L->opts[NGAME_OPT_DEBUG] != 0; changed(); }
    }
    if (gi >= 0 && (ex == NGAME_EXIT_NOTFOUND || ex == NGAME_EXIT_NOLOAD)) {   /* not played */
        rec_t *r = rec_of(&games[gi], 0);
        if (r && r->seq == sv.seq && L->fe[1] + 1 == sv.seq) { r->seq = L->fe[0]; sv.seq = L->fe[1]; changed(); find_hero(); }
    }
    if (ex == NGAME_EXIT_SETTINGS && gi >= 0) open_game(gi, S_HOME);
    else if (ex == NGAME_EXIT_NOTFOUND) say("Game not found");
    else if (ex == NGAME_EXIT_NOLOAD) {
        say("Couldn't load");
    }
    L->content[0] = 0; L->exit = 0;
    save_flush();
}

int nano_example_main(const struct nanoos_api *api) {
    A = api;
    L = NGAME_API_TABLE(api) >= 33 && api->launch && api->launch->magic == NGAME_LAUNCH_MAGIC ? api->launch : 0;
    if (L) { L->next[0] = 0; L->back[0] = 0; }   /* Home from Arcade: back to the iPod */
    if (nano_app_init(api) != 0) return 1;
    int mrc = nano_fs_mount();
    mount_rc = mrc;
    ro_mount = !mrc && nano_fs_read_only();
    save_load();
    if (mrc == 0) scan_all();
    disk_check();
    build_list();
    returned();
    if (ro_mount) say_long("Saving off until you restart the iPod");
#ifdef ARCADE_EMU_SCRIPT
    script_load();
#endif
    if (disk_diag[0]) say_long(mrc ? "Disk not readable" : "No games");

    int down = 0, armed = 0, dragging = 0, consumed = 0, press = -1, sx = 0, sy = 0, lx = 0, ly = 0, s0 = 0;
    int vel = 0, dirty = 2;   /* vel: fling speed, 1/16 px per frame */
    uint32_t t0 = 0, last = A->usec(), toast_shown = 0;
    for (;;) {
        unsigned keys = A->input_poll ? A->input_poll() : 0;
        if (keys & NGAME_HOME) {
            if (screen == S_HOME) break;
            act(ID_BACK); dirty = 2;
        }
        int x, y, t = finger(&x, &y);
#ifdef ARCADE_TOUCHDBG
        if (t && !dirty) dirty = 1;
#endif
        uint32_t now = A->usec();
        if (!armed) { if (!t) armed = 1; t = 0; }
        if (t && !down) {   /* finger down */
            down = 1; dragging = 0; consumed = 0; vel = 0;
            sx = lx = x; sy = ly = y; t0 = now; s0 = scroll[screen];
            press = hit(x, y);
            hot_id = press; dirty = 2;
#ifdef ARCADE_TOUCHDBG
            dbg_hot = press;
#endif
        } else if (t && down) {   /* moving */
            if (!dragging && (y - sy > 8 || sy - y > 8) && sy >= top_of(screen) && max_scroll() > 0) { dragging = 1; hot_id = -1; dirty = 2; }
            if (dragging) {
                int ns = s0 - (y - sy), m = max_scroll();
                if (ns < 0) ns = 0; if (ns > m) ns = m;
                if (ns != scroll[screen]) { scroll[screen] = ns; dirty = 2; }
                vel = (ly - y) * 16;
            }
            if (!dragging && !consumed && press >= 0 && holdable(press) && now - t0 > 500000u && hit(x, y) == press) {
                consumed = 1; hot_id = -1; hold(press); dirty = 2;
            }
            if (!dragging && hot_id >= 0 && hit(x, y) != press) { hot_id = -1; dirty = 2; }
            lx = x; ly = y;
        } else if (!t && down) {   /* lifted */
            down = 0; hot_id = -1; dirty = 2;
            if (!dragging && !consumed && press >= 0 && hit(lx, ly) == press) {
                if (act(press)) break;
            }
            if (!dragging) vel = 0;
        }
        if (!down && vel) {   /* fling */
            if (now - last >= 16000u) {
                int ns = scroll[screen] + vel / 16, m = max_scroll();
                if (ns < 0) { ns = 0; vel = 0; } if (ns > m) { ns = m; vel = 0; }
                scroll[screen] = ns;
                vel = vel * 15 / 16; if (vel > -16 && vel < 16) vel = 0;
                dirty = 2;
            }
        }
        if (scroll[screen] > max_scroll()) { scroll[screen] = max_scroll(); dirty = 2; }
        if (toast[0] && !toast_shown) { toast_shown = 1; dirty = 2; }
        if (toast[0] && (int32_t)(toast_until - now) <= 0) { toast[0] = 0; toast_shown = 0; dirty = 2; }
        if (dirty && now - last >= 16000u && A->lcd_ready()) { present(); --dirty; last = now; }
        A->lcd_service();
    }
    save_flush();
    return 0;
}
