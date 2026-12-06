#include <stdio.h>
// BIOS console hooks are inactive for the closed test executable.
int putc(int c, FILE *stream) {
    (void)stream;
    return c;
}
int putchar(int c) { return c; }
