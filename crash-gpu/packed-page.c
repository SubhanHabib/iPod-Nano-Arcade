/* Keep the original page layout usable and inflate individually packed pages
   on demand. The decompressor lives on the game heap, away from the GL stack. */
#include "ns.h"
#include <miniz.h>
#include "device_alloc.h"

extern void *hb_os_alloc(unsigned);
extern unsigned hb_fs_size(const char *);
extern unsigned hb_fs_read_chunked(const char *, void *, unsigned);
extern page *__real_nano_load_page(int, int);
extern unsigned crash_error;

page *__wrap_nano_load_page(int lid, int idx) {
    char path[64];
    int length = sprintf(path, "/Data/Crash/%02x/%02x", lid, idx);
    if (hb_fs_size(path))
        return __real_nano_load_page(lid, idx);

    memcpy(path + length, ".z", 3);
    size_t bytes = hb_fs_size(path);
    if (!bytes || bytes >= PAGE_SIZE) {
        crash_error = 3;
        crash_fail();
    }
    uint8_t *packed = crash_malloc(bytes);
    if (hb_fs_read_chunked(path, packed, bytes) != bytes) {
        crash_error = 4;
        crash_fail();
    }
    page *result = crash_malloc(PAGE_SIZE);
    tinfl_decompressor *decoder = crash_malloc(sizeof(*decoder));
    tinfl_init(decoder);
    size_t consumed = bytes, produced = PAGE_SIZE;
    tinfl_status status = tinfl_decompress(decoder, packed, &consumed, result->data,
            result->data, &produced, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    crash_free(decoder);
    crash_free(packed);
    if (status != TINFL_STATUS_DONE || consumed != bytes || produced != PAGE_SIZE || result->magic != MAGIC_PAGE) {
        crash_error = 3;
        crash_fail();
    }
    return result;
}
