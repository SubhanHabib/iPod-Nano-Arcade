// The performance build has no libc file descriptors. Cartridge I/O uses the
// Nano file loader; the small libc arena is reserved for newlib's own bookkeeping.
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
int _close(int fd) { (void)fd; errno=EBADF; return -1; }
int _read(int fd,void *p,int n) { (void)fd; (void)p; (void)n; errno=EBADF; return -1; }
int _write(int fd,const void *p,int n) { (void)fd; (void)p; (void)n; errno=EBADF; return -1; }
int _lseek(int fd,int off,int origin) { (void)fd; (void)off; (void)origin; errno=EBADF; return -1; }
void *_sbrk(ptrdiff_t increment) {
    static uint64_t arena[1024];
    static size_t used;
    if(increment < -(ptrdiff_t)used || increment > (ptrdiff_t)(sizeof(arena)-used)) {
        errno=ENOMEM;
        return (void*)-1;
    }
    void *old=(uint8_t*)arena+used;
    used+=increment;
    return old;
}
