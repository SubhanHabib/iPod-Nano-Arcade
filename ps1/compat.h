#ifndef __ASSEMBLER__
#pragma once
#include <stdlib.h>
#include <stdio.h>
void *malloc(size_t);
void free(void *);
void exit(int);
#undef putc
#undef putchar
#define putc psxe_console_putc
#define putchar psxe_console_putchar
int psxe_console_putc(int, FILE *);
int psxe_console_putchar(int);
#undef stdout
#define stdout ((FILE *)0)

#endif
