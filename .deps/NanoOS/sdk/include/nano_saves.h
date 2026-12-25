/* Game saves: the holding file between NanoOS and the iPod's own OS.
 *
 * NanoOS can overwrite a file's 4 KiB sectors but cannot create or resize files, so a core
 * writes its saves into one file that Arcade's launcher made, NSV_PATH. The next time Arcade is
 * opened from the iPod's menu the launcher (launcher/saves.c), which has the iPod OS's file
 * calls, copies each one to its ordinary file ("Game.sav", "Game.srm", a .mcr memory card...).
 *
 * The file is NSV_SLOTS slots of NSV_SLOT_BYTES: one head sector, then the save's bytes. A new
 * version always goes to a slot that does not hold the newest version of any save, head last,
 * so a power cut leaves the version before it. The newest sequence number for a path wins. */
#ifndef NANO_SAVES_H
#define NANO_SAVES_H
#include <stdint.h>

#define NSV_PATH        "/Data/ArcadeSaves.bin"
#define NSV_MAGIC       0x31565341u          /* "ASV1" */
#define NSV_SLOTS       12u
#define NSV_SLOT_BYTES  0x24000u             /* 36 sectors: the head and up to 35 of data */
#define NSV_FILE_BYTES  (NSV_SLOTS * NSV_SLOT_BYTES)
#define NSV_MAX_BYTES   (35u * 4096u)
#define NSV_PATH_MAX    256u

/* What the ordinary file held when the game loaded it: tells the launcher whether someone has
 * put another file there since. */
struct nsv_base { uint32_t exists, size, crc; };
struct nsv_head {
    uint32_t magic, seq, size, crc;          /* crc of the save's bytes */
    struct nsv_base base;
    uint32_t reserved[8];
    char path[NSV_PATH_MAX];
    uint32_t head_crc;                       /* of everything above */
};

static inline uint32_t nsv_crc(uint32_t crc, const void *data, uint32_t n) {   /* CRC-32; start with 0 */
    static const uint32_t t[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu, 0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu, 0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu };
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    while (n--) { crc ^= *p++; crc = crc >> 4 ^ t[crc & 15u]; crc = crc >> 4 ^ t[crc & 15u]; }
    return ~crc;
}
static inline uint32_t nsv_head_crc(const struct nsv_head *h) { return nsv_crc(0, h, (uint32_t)((const char *)&h->head_crc - (const char *)h)); }
static inline int nsv_head_ok(const struct nsv_head *h) {
    return h->magic == NSV_MAGIC && h->seq && h->size && h->size <= NSV_MAX_BYTES && h->path[0] == '/' &&
           !h->path[NSV_PATH_MAX - 1] && h->head_crc == nsv_head_crc(h);
}

/* ---- NanoOS side (sdk/src/nano_saves.c), after nano_fs_mount() ---- */
/* 1 if saves can be written: the holding file exists and the disk is not read-only. */
int nano_saves_ready(void);
/* The newest save for path: first the holding file, then the ordinary file. Returns its size
 * (cap at most is copied to buf), 0 if there is none, -1 if it is there but cannot be read.
 * base is filled for the next nano_saves_store of the same path. */
int nano_saves_load(const char *path, void *buf, uint32_t cap, struct nsv_base *base);
/* 0 on success. */
int nano_saves_store(const char *path, const void *data, uint32_t size, const struct nsv_base *base);
#endif
