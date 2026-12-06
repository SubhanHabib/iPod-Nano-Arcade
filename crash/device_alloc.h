#pragma once
#include <stdio.h>
#include <stdlib.h>
void *crash_malloc(size_t);
void *crash_calloc(size_t, size_t);
void *crash_realloc(void *, size_t);
void crash_free(void *);
void crash_fail(void);
#define malloc crash_malloc
#define calloc crash_calloc
#define realloc crash_realloc
#define free crash_free
#define abort crash_fail
#define printf(...) ((void)0)
