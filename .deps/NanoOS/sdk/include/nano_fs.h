#ifndef NANOOS_SDK_FS_H
#define NANOOS_SDK_FS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nano_file nano_file_t;

/* Mount the iPod NAND HFS+ volume (idempotent). Returns 0 on success or < 0 on error. */
int nano_fs_mount(void);
/* 1 when the volume mounted read-only (saves fail until a restart), else 0. */
int nano_fs_read_only(void);
void nano_fs_diag(uint32_t out[12]);
void nano_fs_root(uint32_t out[4]);
/* The last page records the mount read (4 x 4 words), for a failed mount's report. */
void nano_fs_record(uint32_t out[16]);
void nano_fs_lasterr(uint32_t out[8]);
void nano_fs_more(uint32_t out[12]);
/* A failed mount's report as short lines for the screen; returns the length. */
int nano_fs_probe_text(char *out, unsigned cap);

/* Open a read-only file by HFS+ path (e.g., "/Apps/Data/Shmup/data/config.cfg"). */
nano_file_t *nano_fs_open(const char *path);

/* Return file size in bytes. */
/* Calls each(arg, name, is_dir) for every entry in a folder (ASCII names only) until it
 * returns nonzero. Returns 0, or <0 if the folder is missing. Do not open files from the callback. */
int nano_fs_list(const char *dir, int (*each)(void *arg, const char *name, int is_dir), void *arg);
uint64_t nano_fs_size(const nano_file_t *f);

/* Read up to `len` bytes from current cursor; returns bytes read or < 0 on error. */
int nano_fs_read(nano_file_t *f, void *buf, uint32_t len);

/* Positional read at byte offset `off`; returns bytes read or < 0 on error. */
int nano_fs_pread(nano_file_t *f, uint64_t off, void *buf, uint32_t len);

/* Seek cursor (whence: 0=SEEK_SET, 1=SEEK_CUR, 2=SEEK_END). Returns 0 or -1. */
int nano_fs_seek(nano_file_t *f, int64_t offset, int whence);

/* Return current byte offset. */
uint64_t nano_fs_tell(const nano_file_t *f);

/* Close file handle and release resources. */
void nano_fs_close(nano_file_t *f);

/* Convenience: read entire file into a malloc'd buffer (+1 NUL byte). Caller frees. */
void *nano_fs_read_all(const char *path, uint32_t *out_size);

/* One small save per game (runtime/storage save.h): a two-slot, power-safe envelope inside an
 * existing 32 KiB regular file. The file must already exist (create it zero-filled from the host
 * in Disk Mode); nothing is ever allocated on the iPod. game_id is nonzero and identifies the game;
 * a different schema reads as empty. Payloads are at most NANO_FS_SAVE_MAX bytes.
 * open: 0 = has a save, 1 = empty (prepared, no save yet), < 0 = missing, wrong size or error.
 * load: 0 with *len set, < 0 on error or when empty. store: 0 after a verified write (~20 ms). */
#define NANO_FS_SAVE_MAX 16320u
int nano_fs_save_open(const char *path, uint32_t game_id, uint32_t schema);
int nano_fs_save_load(void *buf, uint32_t cap, uint32_t *len);
int nano_fs_save_store(const void *buf, uint32_t len);
/* Overwrites four distinct whole 4 KiB sectors (numbers from the file's start) of an existing file
 * with data16k (4-byte aligned) in one flash program: after a power loss all four are new or none.
 * 0 on success; after a failure no more writes work until the next mount. */
int nano_fs_write_page(nano_file_t *f, const uint32_t sector[4], const void *data16k);

#ifdef __cplusplus
}
#endif

#endif /* NANOOS_SDK_FS_H */
