#ifndef NS_FAT_H
#define NS_FAT_H
#include "hfs.h"
/* Read-only FAT32 behind the ns_hfs_* calls: an iPod set up on Windows has FAT32, one set up
 * on a Mac HFS+. hfs.c calls these for a FAT volume; nothing else should. In a FAT volume
 * offset/bytes are the data area, block_size the cluster size, and an extent or fork id n is
 * cluster n+2 resp. n. cat_node holds a directory piece, ext_node a 4096-byte FAT window. */
/* 1 when the 512 bytes are a FAT32 boot sector. */
int ns_fat_boot(const unsigned char *sector512);
int ns_fat_mount(struct ns_hfs *,const unsigned char *boot512,uint64_t volume_offset,uint64_t volume_bytes);
int ns_fat_root(struct ns_hfs *,struct ns_file *);
int ns_fat_lookup(struct ns_hfs *,const struct ns_file *dir,const char *name,unsigned len,struct ns_file *);
int ns_fat_list(struct ns_hfs *,const struct ns_file *dir,int (*each)(void *,const char *,uint32_t),void *);
/* The cluster holding logical cluster n, for a file with more than eight fragments. */
int ns_fat_extent(struct ns_hfs *,const struct ns_fork *,uint32_t logical,struct ns_extent *);
#endif
