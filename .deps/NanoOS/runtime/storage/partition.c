#include "partition.h"
#include "fat.h"
#include "mount.h"
static uint32_t be16(const unsigned char *p){return (uint32_t)p[0]<<8|p[1];}
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint32_t le32(const unsigned char *p){return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
/* An MBR counts in the disk's own sectors: 512 bytes, or 4096 on a nano 7G. Take the unit that
 * has the expected volume at its start; 512 when neither does. */
static int mbr_volume(ns_bytes_read read,void *opaque,uint64_t off,uint64_t size,const unsigned char *p,int hfs,
                      uint64_t *start,uint64_t *length){
 unsigned char b[512];uint32_t first=le32(p+8),count=le32(p+12);
 for(unsigned unit=512;unit<=4096;unit*=8){
  uint64_t s=(uint64_t)first*unit;
  if(!s||size<2048||s>size-2048)continue;
  int rc=read(opaque,off+s+(hfs?1024:0),b,512);if(rc)return rc;
  if(hfs?be16(b)!=0x482b&&be16(b)!=0x4858:!ns_fat_boot(b))continue;
  *start=s;*length=(uint64_t)count*unit;
  /* a table a little larger than the chip's map is harmless: reads are bounded below it */
  if(!hfs&&*length>size-s)*length=size-s;
  return *length?0:NS_FORMAT;
 }
 if(!hfs)return NS_FORMAT;
 *start=(uint64_t)first*512;*length=(uint64_t)count*512;return 0;
}
int ns_partition_hfs(ns_bytes_read read,void *opaque,uint64_t off,uint64_t size,uint64_t *vo,uint64_t *vs){
 if(!read||!vo||!vs||size<512||off>UINT64_MAX-size)return NS_ARGUMENT;
 unsigned char b[512];int rc=read(opaque,off,b,512);if(rc)return rc;
 uint64_t start=0,length=0;unsigned found=0;
 if(be16(b)==0x4552){
  uint32_t block=be16(b+2),blocks=be32(b+4);
  if(block<512||block>32768||(block&(block-1))||!blocks||(uint64_t)blocks*block>size)return NS_FORMAT;
  rc=read(opaque,off+block,b,512);if(rc)return rc;
  uint32_t entries=be32(b+4);if(!entries||entries>4096||entries>=blocks)return NS_FORMAT;
  for(unsigned i=1;i<=entries;++i){
   if(i>1){rc=read(opaque,off+(uint64_t)i*block,b,512);if(rc)return rc;}
   if(be16(b)!=0x504d||be32(b+4)!=entries)return NS_FORMAT;
   static const char type[]="Apple_HFS";unsigned j=0;for(;j<9;++j)if(b[48+j]!=(unsigned char)type[j])break;
   if(j!=9||b[57])continue;
   uint32_t first=be32(b+8),count=be32(b+12);
   if(!first||first>=blocks||!count||count>blocks-first)return NS_FORMAT;
   start=(uint64_t)first*block;length=(uint64_t)count*block;++found;
  }
 }else if((b[510]==0x55&&b[511]==0xaa)||ns_fat_boot(b)){
  /* the table first: sector 0 of a Windows iPod can also hold a FAT32 boot template */
  int bare=ns_fat_boot(b);
  for(unsigned i=0;i<4;++i){const unsigned char *p=b+446+i*16;
   int hfs=p[4]==0xaf;if(!hfs&&p[4]!=0x0b&&p[4]!=0x0c&&p[4]!=0x0e)continue;
   if(bare&&(!le32(p+8)||!le32(p+12)))continue;
   rc=mbr_volume(read,opaque,off,size,p,hfs,&start,&length);if(rc){if(bare)continue;return rc;}
   if(!start||!length||start>size||length>size-start)return NS_FORMAT;
   ++found;
  }
 if(!found&&bare){start=0;length=size;found=1;}
 }else return NS_UNSUPPORTED;
 if(!found)return NS_NOT_FOUND;
 if(found!=1)return NS_CONFLICT;
 *vo=off+start;*vs=length;return 0;
}
int ns_partition_find(ns_bytes_read read,void *opaque,uint64_t size,uint64_t *prefix,uint64_t *vo,uint64_t *vs){
 uint64_t home=(uint64_t)0xc040<<12;
 if(!prefix||size<=home)return NS_FORMAT;
 *prefix=home;
 int rc=ns_partition_hfs(read,opaque,home,size-home,vo,vs);
 for(uint64_t p=0;rc&&rc!=NS_TIMEOUT&&p<((uint64_t)1<<30)&&p<size;p+=(uint64_t)1<<18){
  unsigned char h[512];
  if(p==home||read(opaque,p,h,512))continue;
  if(be16(h)!=0x4552&&!(h[510]==0x55&&h[511]==0xaa))continue;
  if(!ns_partition_hfs(read,opaque,p,size-p,vo,vs)){*prefix=p;return 0;}
 }
 return rc;
}
