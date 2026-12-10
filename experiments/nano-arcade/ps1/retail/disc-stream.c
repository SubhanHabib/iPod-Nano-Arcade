// Build the pinned SDK file adapter here so sequential reads can reuse one open
// file during a cache refill. Its object and scratch cache stay private to this app.
#include "hb_fs.c"

bool nano_disc_open(const char *path) {
    fobj_t file;
    return fobj_begin(&file, s_oneshot_obj, fs_scratch_cache(), path, false, FS_MAIN_VOLUME);
}
uint32_t nano_disc_read(void *dest, uint32_t bytes) {
    uint64_t got = 0;
    if (FOBJ_READ(s_oneshot_obj, bytes, dest, (uint32_t *)&got) != 0) return 0;
    return (uint32_t)got;
}
void nano_disc_close(void) { FOBJ_CLOSE(s_oneshot_obj); }
