#ifndef NS_PARTITION_H
#define NS_PARTITION_H
#include "hfs.h"
/* Discover the unique HFS+ or FAT32 partition from an Apple partition map or MBR (an iPod
 * set up on a Mac or on Windows), or a FAT32 volume with no partition table.
 * Offsets are bytes; read callback is relative to its whole backing device. */
int ns_partition_hfs(ns_bytes_read,void *,uint64_t disk_offset,uint64_t disk_bytes,
                      uint64_t *volume_offset,uint64_t *volume_bytes);
/* Find the exported disk on the whole chip: at the N31 place (prefix 0xc040 sectors) first,
 * then in 256 KB steps up to 1 GB. The first error is kept when nothing is found. */
int ns_partition_find(ns_bytes_read,void *,uint64_t chip_bytes,uint64_t *prefix,
                      uint64_t *volume_offset,uint64_t *volume_bytes);
#endif
