#include "cartridge.h"
#include "port.h"
#include "hb_sdk.h"
#include "hb_raw_surface.h"
#include <string.h>

#define ROM_DIR "/Data/N64/"
enum { MAX_GAMES = 32, NAME_BYTES = 128, PAGE = 6, FIRST_ROW = 42, ROW_HEIGHT = 48 };
static char games[MAX_GAMES][NAME_BYTES], active[sizeof(ROM_DIR) + NAME_BYTES];
static unsigned entries, page, position;
static bool pressed, opened, legacy;
extern const uint8_t *hb_font8x8_glyph(char ch);
extern bool nano_disc_open(const char *path);
extern uint32_t nano_disc_read(void *data, uint32_t size);
extern void nano_disc_close(void);

static void caption(int x, int y, const char *s, unsigned n) {
    uint32_t *fb = hb_raw_fb();
    for (; n && *s && x + 8 <= hb_raw_w(); --n, ++s, x += 8) {
        const uint8_t *g = hb_font8x8_glyph(*s);
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 8; ++col)
                if (g[row] & (128 >> col)) fb[(y + row) * hb_raw_w() + x + col] = 0xfff4f4f4;
    }
}

static void draw_picker(void) {
    hb_raw_fill(0);
    caption(12, 16, "Nintendo 64", 11);
    for (unsigned i = 0; i < PAGE && page * PAGE + i < entries; ++i) {
        int y = FIRST_ROW + i * ROW_HEIGHT;
        hb_raw_fill_rect(5, y, 230, ROW_HEIGHT - 4, 0x212121);
        const char *name = games[page * PAGE + i];
        if (!*name) { caption(12, y + 17, "Pong", 4); continue; }
        unsigned len = 0, end = strlen(name) - 4;
        while (len < end && !(name[len] == ' ' && name[len+1] == '(')) ++len;
        caption(12, y + (len > 27 ? 10 : 17), name, len);
        if (len > 27) caption(12, y + 23, name + 27, len - 27);
    }
    if (page) caption(12, 351, "< Previous", 10);
    if ((page + 1) * PAGE < entries) caption(174, 351, "Next >", 6);
}

bool n64_picker_open(void) {
    hb_dir_t dir;
    char name[NAME_BYTES];
    bool directory;
    if (hb_fs_dir_open(&dir, ROM_DIR, false)) {
        while (entries < MAX_GAMES - 1 && hb_fs_dir_next(&dir, name, sizeof(name), &directory)) {
            if (directory || name[0] == '.' || strchr(name, '/')) continue;
            size_t len = strlen(name);
            if (len <= 4 || len >= NAME_BYTES - 1 || name[len-4] != '.' ||
                (name[len-3] | 32) != 'z' || strcmp(name + len - 2, "64")) continue;
            unsigned at = entries;
            while (at && strcmp(games[at-1], name) > 0) {
                memcpy(games[at], games[at-1], NAME_BYTES);
                --at;
            }
            strcpy(games[at], name);
            ++entries;
        }
        hb_fs_dir_close(&dir);
    }
    legacy = !entries;
    if (legacy) return false; /* Existing single-cartridge installation. */
    if (hb_fs_exists(ROM_DIR "Cart/size.bin")) games[entries++][0] = 0;
    draw_picker();
    return true;
}

bool n64_picker_touch(const hb_spoint_t *t) {
    if (!t->down) { pressed = false; return false; }
    if (pressed) return false;
    pressed = true;
    if (t->y >= 334 && t->y < 393) {
        if (t->x < 120 && page) --page;
        else if (t->x >= 120 && (page + 1) * PAGE < entries) ++page;
        draw_picker();
        return false;
    }
    if (t->y < FIRST_ROW || t->y >= FIRST_ROW + PAGE * ROW_HEIGHT) return false;
    unsigned slot = page * PAGE + ((unsigned)t->y - FIRST_ROW) / ROW_HEIGHT;
    if (slot >= entries) return false;
    legacy = !games[slot][0];
    if (!legacy) { memcpy(active, ROM_DIR, sizeof(ROM_DIR)-1); strcpy(active + sizeof(ROM_DIR)-1, games[slot]); }
    return true;
}

unsigned n64_cart_size(void) {
    if (!legacy) return hb_fs_size(active);
    uint8_t n[4];
    if (hb_fs_read(ROM_DIR "Cart/size.bin", n, 4) != 4) return 0;
    return (uint32_t)n[0] << 24 | (unsigned)n[1] << 16 | (unsigned)n[2] << 8 | n[3];
}

const char *n64_cart_name(void) { return legacy ? "Cart" : active + sizeof(ROM_DIR) - 1; }

void n64_cart_close(void) {
    if (opened) nano_disc_close();
    opened = false;
    position = 0;
}

bool n64_read_at(unsigned offset, void *dest, unsigned bytes) {
    if (legacy) {
        static const char hex[] = "0123456789abcdef";
        char file[] = ROM_DIR "Cart/0000.bin";
        unsigned page_id = offset / 32768;
        for (unsigned i = 0; i < 4; ++i) file[sizeof(file)-6-i] = hex[(page_id >> (4*i)) & 15];
        return hb_fs_read_chunked(file, dest, bytes) == bytes;
    }
    if (opened && offset < position) n64_cart_close();
    if (!opened) {
        opened = nano_disc_open(active);
        if (!opened) return false;
    }
    while (position < offset) {
        unsigned n = offset - position;
        if (n > bytes) n = bytes;
        if (nano_disc_read(dest, n) != n) { n64_cart_close(); return false; }
        position += n;
    }
    if (nano_disc_read(dest, bytes) != bytes) { n64_cart_close(); return false; }
    position += bytes;
    return true;
}
