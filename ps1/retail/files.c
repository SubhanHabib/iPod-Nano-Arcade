#include "disc-format.h"
#include "../native/pack.h"
#include <lrc_hash.h>
#include "../../battery.h"
#include "../../video.h"
#include <stdbool.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include "dirent.h"

extern uint32_t hb_fs_read_chunked(const char *, void *, uint32_t);
extern uint32_t hb_fs_size(const char *);
extern uint32_t hb_time_uptime_us(void);
static struct {
    char magic[8];
    uint32_t length, chunk;
    uint32_t crc[MAX_CHUNKS];
} index_file;
#define WINDOW (32u * DISC_SECTOR)
static uint8_t cache[WINDOW], scratch[8192];
static uint32_t window_crc[DISC_CHUNK / WINDOW], checked_page;
extern bool nano_disc_open(const char *);
extern uint32_t nano_disc_read(void *, uint32_t);
extern void nano_disc_close(void);
static struct {
    bool open;
    uint32_t pos;
} handles[12];
static uint32_t cached_plus_one;
static bool disc_error;
extern const char *nano_library_disc(const char *);

bool retail_media_ready(void) {
    uint32_t n = hb_fs_size(nano_library_disc("disc.idx"));
    if (n < 20 || n > sizeof(index_file) || hb_fs_read_chunked(nano_library_disc("disc.idx"), &index_file, n) != n)
        return false;
    uint32_t len = index_file.length;
    bool valid = !memcmp(index_file.magic, "NANOCD01", 8) && index_file.chunk == DISC_CHUNK && len &&
           len <= DISC_CHUNK * MAX_CHUNKS && !(len % DISC_SECTOR) &&
           n == 16 + 4 * ((len - 1) / DISC_CHUNK + 1);
    if (valid) nano_battery_identify((const uint8_t *)&index_file, n);
    return valid;
}
bool retail_media_error(void) { return disc_error; }
static uint32_t crc_update(uint32_t crc, const uint8_t *data, uint32_t length) {
    static uint32_t table[256];
    if (!table[1]) {
        for (unsigned i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (unsigned bit = 0; bit < 8; ++bit) v = (v >> 1) ^ ((0u - (v & 1u)) & 0xedb88320u);
            table[i] = v;
        }
    }
    for (uint32_t i = 0; i < length; ++i) crc = (crc >> 8) ^ table[(crc ^ data[i]) & 255];
    return crc;
}

#ifdef NANO_PAL_PAGES
bool nano_is_pal_harry_disc(void) {
    uint32_t chunks = (index_file.length - 1) / DISC_CHUNK + 1;
    uint32_t crc = crc_update(0xffffffffu, (const uint8_t *)&index_file, 16 + chunks * 4);
    return (crc ^ 0xffffffffu) == 0x5ab189bdu;
}
#endif

/* Reuse the disc cache for the small, optional module, then refill the
 * next requested sector from disc. The SDK sees the exact bytes we hash. */
const void *nano_native_image(void) {
    static const struct { uint32_t crc, size; uint8_t sha[32]; } known[] = {
#include "../native/accepted.inc"
    };
    const char *path = nano_library_disc("native.hbapp");
    uint32_t size = hb_fs_size(path);
    if (!size || size > sizeof(cache)) return NULL;
    uint32_t count = (index_file.length - 1) / DISC_CHUNK + 1;
    uint32_t crc = crc_update(0xffffffffu, (const uint8_t *)&index_file, 16 + count * 4) ^ 0xffffffffu;
    for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (size != known[i].size || crc != known[i].crc) continue;
        cached_plus_one = 0;
        checked_page = 0;
        if (hb_fs_read_chunked(path, cache, size) != size) return NULL;
        struct sha256_state digest;
        uint8_t sha[32];
        sha256_stream_init(&digest, 0);
        sha256_stream_update(&digest, cache, size);
        sha256_stream_final(&digest, sha);
        return memcmp(sha, known[i].sha, sizeof(sha)) == 0 ? cache : NULL;
    }
    return NULL;
}

static bool load_window_body(uint32_t pos);
static bool load_window(uint32_t pos) {
    uint32_t start = hb_time_uptime_us();
    bool ok = load_window_body(pos);
    if (nano_video && nano_video->add_time) nano_video->add_time(ARCADE_TIME_DISC, hb_time_uptime_us() - start);
    return ok;
}

static bool load_window_body(uint32_t pos) {
    uint32_t window = pos / WINDOW;
    if (cached_plus_one == window + 1) return true;
    cached_plus_one = 0;
    uint32_t page = pos / DISC_CHUNK, wanted = (pos % DISC_CHUNK) / WINDOW;
    uint32_t length = index_file.length - page * DISC_CHUNK;
    if (length > DISC_CHUNK) length = DISC_CHUNK;
    char path[] = "0000.bin";
    for (unsigned i = 0; i < 4; ++i)
        path[i] = "0123456789abcdef"[(page >> (12 - 4*i)) & 15];

    bool opened = nano_disc_open(nano_library_disc(path));
    if (!opened) goto failed;
    bool verify_page = checked_page != page + 1;
    uint32_t page_crc = ~0u;
    for (uint32_t start = 0, i = 0; start < length; start += WINDOW, ++i) {
        uint32_t amount = length - start < WINDOW ? length - start : WINDOW;
        uint32_t crc = ~0u;
        for (uint32_t offset = 0; offset < amount;) {
            uint32_t n = amount - offset;
            if (n > sizeof(scratch)) n = sizeof(scratch);
            uint8_t *dest = i == wanted ? cache + offset : scratch;
            if (nano_disc_read(dest, n) != n) goto failed;
            if (verify_page) page_crc = crc_update(page_crc, dest, n);
            if (verify_page || i == wanted) crc = crc_update(crc, dest, n);
            offset += n;
        }
        if (verify_page) window_crc[i] = ~crc;
        else if (i == wanted) {
            if (~crc != window_crc[i]) goto failed;
            break;
        }
    }
    if (verify_page && ~page_crc != index_file.crc[page]) goto failed;
    checked_page = page + 1;
    cached_plus_one = window + 1;
    nano_disc_close();
    return true;
failed:
    if (opened) nano_disc_close();
    disc_error = true;
    checked_page = 0;
    errno = EIO;
    return false;
}

static bool virtual_disc(const char *p) { return !strcmp(p, DISC_DIRECTORY "/Game.bin"); }
int _open(const char *path, int flags, ...) {
    if (!virtual_disc(path)) {
        errno = ENOENT;
        return -1;
    }
    if (flags & O_ACCMODE) {
        errno = EROFS;
        return -1;
    }
    for (int i = 3; i < 12; i++)
        if (!handles[i].open) {
            handles[i].open = true;
            handles[i].pos = 0;
            return i;
        }
    errno = EMFILE;
    return -1;
}
static bool valid(int fd) {
    if (fd >= 3 && fd < 12 && handles[fd].open)
        return true;
    errno = EBADF;
    return false;
}
int _close(int fd) {
    if (!valid(fd))
        return -1;
    handles[fd].open = false;
    return 0;
}
off_t _lseek(int fd, off_t delta, int mode) {
    if (!valid(fd))
        return -1;
    int64_t start = mode == SEEK_SET   ? 0
                    : mode == SEEK_CUR ? (int64_t)handles[fd].pos
                    : mode == SEEK_END ? (int64_t)index_file.length
                                       : -1;
    int64_t pos = start + delta;
    if (start < 0 || pos < 0 || pos > INT32_MAX) {
        errno = EINVAL;
        return -1;
    }
    return handles[fd].pos = (uint32_t)pos;
}
ssize_t _read(int fd, void *out, size_t n) {
    if (!valid(fd))
        return -1;
    uint32_t pos = handles[fd].pos;
    if (pos >= index_file.length)
        return 0;
    if (n > index_file.length - pos)
        n = index_file.length - pos;
    size_t done = 0;
    while (done < n) {
        uint32_t offset = pos % WINDOW;
        if (!load_window(pos))
            return done ? (ssize_t)done : -1;
        size_t take = WINDOW - offset;
        if (take > n - done)
            take = n - done;
        memcpy((uint8_t *)out + done, cache + offset, take);
        done += take;
        pos += take;
        handles[fd].pos = pos;
    }
    return done;
}
static int file_stat(struct stat *s) {
    memset(s, 0, sizeof(*s));
    s->st_mode = S_IFREG | 0444;
    s->st_size = index_file.length;
    return 0;
}
int _stat(const char *p, struct stat *s) {
    if (!virtual_disc(p)) {
        errno = ENOENT;
        return -1;
    }
    return file_stat(s);
}
int _fstat(int fd, struct stat *s) { return valid(fd) ? file_stat(s) : -1; }
int _isatty(int fd) { return fd >= 0 && fd <= 2; }
ssize_t _write(int fd, const void *p, size_t n) {
    (void)p;
    if (fd == 1 || fd == 2)
        return n;
    errno = EROFS;
    return -1;
}
DIR *opendir(const char *p) {
    (void)p;
    errno = ENOENT;
    return NULL;
}
struct dirent *readdir(DIR *d) {
    (void)d;
    return NULL;
}
int closedir(DIR *d) {
    (void)d;
    return 0;
}
#include <sys/time.h>
int _gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    uint32_t t = hb_time_uptime_us();
    tv->tv_sec = t / 1000000;
    tv->tv_usec = t % 1000000;
    return 0;
}
