#pragma once
#include <stdint.h>
#define DISC_DIRECTORY "/Data/PS1"
#define DISC_MANIFEST DISC_DIRECTORY "/disc.idx"
#define DISC_SECTOR 2352u
#define DISC_CHUNK (256u * DISC_SECTOR)
#define MAX_CHUNKS 2048u
