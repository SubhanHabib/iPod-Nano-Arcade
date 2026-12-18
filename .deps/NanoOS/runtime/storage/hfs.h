#ifndef NS_HFS_H
#define NS_HFS_H
#include <stdint.h>
#include "sftl.h"
enum { NS_NOT_FOUND=-11, NS_NOT_FILE=-12 };
#define NS_NAME_BYTES 766u /* 255 UTF-16 units as UTF-8, and the NUL */
static inline unsigned ns_utf8_put(char *o,uint32_t c){
 if(c<0x80){o[0]=(char)c;return 1;}
 if(c<0x800){o[0]=(char)(0xc0|c>>6);o[1]=(char)(0x80|(c&63));return 2;}
 if(c<0x10000){o[0]=(char)(0xe0|c>>12);o[1]=(char)(0x80|(c>>6&63));o[2]=(char)(0x80|(c&63));return 3;}
 o[0]=(char)(0xf0|c>>18);o[1]=(char)(0x80|(c>>12&63));o[2]=(char)(0x80|(c>>6&63));o[3]=(char)(0x80|(c&63));return 4;
}
typedef int (*ns_bytes_read)(void *,uint64_t,void *,uint32_t);
struct ns_extent {uint32_t start,count;};
struct ns_fork {uint64_t size;uint32_t blocks,id;uint8_t type;struct ns_extent extent[8];};
struct ns_tree {uint32_t first,last,nodes,size,root;};
struct ns_hfs {
 ns_bytes_read read;void *opaque;uint64_t offset,bytes;
 uint32_t block_size,blocks,shift,mounted,attributes;
 struct ns_fork catalog,overflow;
 struct ns_tree cat_tree,ext_tree;
 unsigned char *cat_node,*ext_node;
 /* FAT32 volume (fat.h): the calls below work the same on it. */
 uint32_t fat,fat_root,walk_id,walk_logical,walk_cluster;uint64_t fat_offset,fat_bytes,fat_window;
};
struct ns_file {uint32_t id,kind;struct ns_fork fork;};
/* Workspace: two separate32768byte node buffers. Read-only HFS+ parser.
 * Paths are UTF-8 with ASCII case folding: a non-ASCII letter matches only as ns_hfs_list
 * gives it (no Unicode case folding or normalization). Hard links, symlinks and filesystem
 * writes are unsupported. */
int ns_hfs_mount(struct ns_hfs *,ns_bytes_read,void *,uint64_t volume_offset,
                 uint64_t volume_bytes,unsigned char *catalog_node,unsigned char *extent_node);
int ns_hfs_open(struct ns_hfs *,const char *absolute_path,struct ns_file *);
/* Calls each(arg,name,kind) for every child of a folder (kind 1 folder, 2 file),
 * names as UTF-8 (at most NS_NAME_BYTES with the NUL), until it returns nonzero. */
int ns_hfs_list(struct ns_hfs *,const char *folder,int (*each)(void *,const char *,uint32_t),void *);
int ns_hfs_pread(struct ns_hfs *,const struct ns_file *,uint64_t offset,
                 void *,uint32_t length,uint32_t *done);
/* Resolve an aligned full logical sector wholly owned by this regular file.
 * Checks every allocation-block segment, including overflow extents. Output
 * is a whole-device4096byte LBA, suitable for a fixed-size data-only update.
 * Does not authorize mutation, allocate blocks or update filesystem metadata. */
int ns_hfs_sector(struct ns_hfs *,const struct ns_file *,uint64_t file_offset,uint32_t *lba);
#endif
