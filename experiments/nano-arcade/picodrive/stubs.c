/* PicoDrive's file and CD-audio paths are never used: the cartridge is read
   through the SDK before PicoCartInsert. These satisfy the link only. */
#include <stddef.h>
#include <sys/stat.h>
#include <sys/time.h>
int _close(int f) { (void)f; return -1; }
int _fstat(int f, struct stat *s) { (void)f; (void)s; return -1; }
int _gettimeofday(struct timeval *t, void *z) { (void)z; if (t) t->tv_sec = t->tv_usec = 0; return 0; }
int _isatty(int f) { (void)f; return 0; }
int _lseek(int f, int o, int w) { (void)f; (void)o; (void)w; return -1; }
int _open(const char *p, int f, int m) { (void)p; (void)f; (void)m; return -1; }
int _read(int f, void *b, size_t n) { (void)f; (void)b; (void)n; return -1; }
int _write(int f, const void *b, size_t n) { (void)f; (void)b; return (int)n; }
void *_sbrk(ptrdiff_t n) { (void)n; return (void *)-1; }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
int _getpid(void) { return 1; }
void _exit(int c) { (void)c; for (;;) {} }
void mp3_update(int *buffer, int length, int stereo) { (void)buffer; (void)length; (void)stereo; }
void mp3_start_play(void *f, int pos) { (void)f; (void)pos; }
