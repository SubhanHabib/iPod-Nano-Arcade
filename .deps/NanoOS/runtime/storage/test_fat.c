/* FAT32 through ns_partition_find + ns_hfs_*: argv = image, prefix bytes, mode.
 * mode "tree": walks the volume and prints "path size sha256" for each file (test_fat.py
 * compares that with what it copied in); "reject": discovery or mount must fail. */
#define _FILE_OFFSET_BITS 64
#include "partition.h"
#include "sha256.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static FILE *file;static uint64_t image_bytes,reads;static int fail;
static int read_bytes(void *p,uint64_t off,void *out,uint32_t n){
 (void)p;++reads;if(fail)return -7;
 if(off>image_bytes||n>image_bytes-off)return NS_ARGUMENT;
 return fseeko(file,(off_t)off,SEEK_SET)||fread(out,1,n,file)!=n?-7:0;
}
static struct ns_hfs fs;static unsigned char cat[32768],ext[32768];
struct names {unsigned n;char name[4096][256];uint32_t kind[4096];};
static int keep(void *a,const char *s,uint32_t kind){struct names *l=a;assert(l->n<4096&&strlen(s)<256);strcpy(l->name[l->n],s);l->kind[l->n++]=kind;return 0;}
static void walk(const char *dir){
 struct names *l=calloc(1,sizeof *l);assert(!ns_hfs_list(&fs,dir,keep,l));
 for(unsigned i=0;i<l->n;++i){char path[1024];snprintf(path,sizeof path,"%s/%s",dir[1]?dir:"",l->name[i]);
  struct ns_file f;assert(!ns_hfs_open(&fs,path,&f)&&f.kind==l->kind[i]);
  if(f.kind==1){walk(path);continue;}
  struct sha256 h;unsigned char d[32];sha_init(&h);
  uint32_t n=(uint32_t)f.fork.size,done;unsigned char *b=malloc(n+1),*q=malloc(n+1);
  assert(!ns_hfs_pread(&fs,&f,0,b,n,&done)&&done==n);sha_update(&h,b,n);sha_final(&h,d);
  /* the same bytes in any order: backwards, then odd sizes at random places */
  for(uint32_t at=n;at;){uint32_t k=at>7777?7777:at;at-=k;assert(!ns_hfs_pread(&fs,&f,at,q,k,&done)&&done==k&&!memcmp(q,b+at,k));}
  for(unsigned t=0;n&&t<300;++t){uint32_t at=(uint32_t)rand()%n,k=(uint32_t)rand()%9000+1,want=n-at<k?n-at:k;
   assert(!ns_hfs_pread(&fs,&f,at,q,k,&done)&&done==want&&!memcmp(q,b+at,want));}
  for(uint32_t at=0;n>=4096&&at<=n-4096;at+=4096){uint32_t lba;int rc=ns_hfs_sector(&fs,&f,at,&lba);
   if(rc)assert(rc==NS_UNSUPPORTED);else assert(!read_bytes(0,(uint64_t)lba<<12,q,4096)&&!memcmp(q,b+at,4096));}
  assert(!ns_hfs_pread(&fs,&f,n,q,9,&done)&&!done);
  printf("%s\t%u\t",path,n);for(unsigned k=0;k<32;++k)printf("%02x",d[k]);puts("");
  for(char *c=path;*c;++c)if(*c>='a'&&*c<='z')*c-=32;
  assert(!ns_hfs_open(&fs,path,&f)&&f.fork.size==n);free(b);free(q);
 }
 free(l);
}
int main(int argc,char **argv){
 assert(argc==4);file=fopen(argv[1],"rb");assert(file);fseeko(file,0,SEEK_END);image_bytes=(uint64_t)ftello(file);
 uint64_t want=strtoull(argv[2],0,0),prefix=0,off=0,bytes=0;int reject=!strcmp(argv[3],"reject");
 int rc=ns_partition_find(read_bytes,0,image_bytes,&prefix,&off,&bytes);
 if(!rc)rc=ns_hfs_mount(&fs,read_bytes,0,off,bytes,cat,ext);
 if(reject){
  struct ns_file f;uint32_t done;static unsigned char b[1<<20];
  if(!rc)rc=ns_hfs_open(&fs,"/Apps/Data/Arcade/GBA/Frag Game (USA).gba",&f);
  if(!rc)rc=ns_hfs_pread(&fs,&f,0,b,sizeof b,&done);
  assert(rc<0);return 0;
 }
 assert(!rc&&prefix==want);walk("/");
 struct ns_file f;uint32_t done;char b[8];
 assert(ns_hfs_open(&fs,"/missing",&f)==NS_NOT_FOUND&&ns_hfs_open(&fs,"/Apps/../x",&f)==NS_UNSUPPORTED);
 assert(!ns_hfs_open(&fs,"/Apps/Data/Arcade/empty.txt",&f)&&!f.fork.size&&!ns_hfs_pread(&fs,&f,0,b,8,&done)&&!done);
 assert(ns_hfs_open(&fs,"/Apps/Data/Arcade/empty.txt/x",&f)==NS_NOT_FILE);
 assert(!ns_hfs_open(&fs,"/Apps/Data/Arcade/GBA/Frag Game (USA).gba",&f));
 fprintf(stderr,"frag: %u clusters, more than 8 pieces: %s\n",f.fork.blocks,f.fork.extent[7].count&&
  f.fork.blocks>f.fork.extent[0].count+f.fork.extent[1].count+f.fork.extent[2].count+f.fork.extent[3].count+f.fork.extent[4].count+f.fork.extent[5].count+f.fork.extent[6].count+f.fork.extent[7].count?"yes":"no");
 fail=1;assert(ns_hfs_pread(&fs,&f,0,b,8,&done)==-7);return 0;
}
