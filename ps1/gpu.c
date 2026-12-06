#include <stdlib.h>
void *psx_gpu_alloc(size_t);
#define malloc psx_gpu_alloc
#include "dev/gpu.c"
