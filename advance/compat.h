#ifndef __ASSEMBLER__
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include <stdlib.h>
#include <string.h>
void *malloc(size_t);
void *realloc(void *, size_t);
char *strncpy(char *, const char *, size_t);
void free(void *);
#ifdef __cplusplus
}
#endif

#endif
