/* Independent implementation of the published FAT32 on-disk format (long names included).
 * All disk values are decoded bytewise; no packed/unaligned native loads. Read-only. */
#include "fat.h"
#define FAT_WINDOW 4096u
#define FAT_DIR_ENTRIES 65536u
static uint32_t le16(const unsigned char *p){return p[0]|(uint32_t)p[1]<<8;}
static uint32_t le32(const unsigned char *p){return le16(p)|le16(p+2)<<16;}
static int power2(uint32_t v){return v&&!(v&(v-1));}
int ns_fat_boot(const unsigned char *b){
 uint32_t bps=le16(b+11);
 static const char kind[]="FAT32";unsigned k=0;while(k<5&&b[82+k]==(unsigned char)kind[k])++k;
 return ((b[510]==0x55&&b[511]==0xaa)||k==5)&&(b[0]==0xeb||b[0]==0xe9)&&bps>=512&&bps<=4096&&power2(bps)&&
        power2(b[13])&&le16(b+14)&&(b[16]==1||b[16]==2)&&!le16(b+17)&&!le16(b+22)&&le32(b+36)&&le32(b+44)>=2;
}
int ns_fat_mount(struct ns_hfs *v,const unsigned char *b,uint64_t offset,uint64_t bytes){
 if(!ns_fat_boot(b))return NS_UNSUPPORTED;
 uint32_t bps=le16(b+11),spc=b[13],reserved=le16(b+14),copies=b[16],fat=le32(b+36),root=le32(b+44);
 uint32_t total=le32(b+32),flags=le16(b+40);if(!total)total=le16(b+19);
 uint64_t meta=reserved+(uint64_t)fat*copies;
 if(le16(b+42)||meta>=total||meta*bps>=bytes)return NS_FORMAT;
 uint32_t clusters=(uint32_t)((total-meta)/spc);
 uint64_t entries=(uint64_t)fat*bps/4;
 if(entries<3)return NS_FORMAT;
 if(clusters>entries-2)clusters=(uint32_t)(entries-2);
 if(!clusters||clusters>0x0ffffff5u||root-2>=clusters)return NS_FORMAT;
 /* mirroring off: only the numbered copy is current */
 uint32_t copy=flags&0x80?flags&15:0;if(copy>=copies)return NS_FORMAT;
 v->fat=1;v->fat_root=root;v->fat_offset=offset+(reserved+(uint64_t)copy*fat)*bps;v->fat_bytes=(uint64_t)fat*bps;
 v->fat_window=UINT64_MAX;v->walk_id=0;
 v->offset=offset+meta*bps;v->blocks=clusters;v->block_size=bps*spc;
 for(v->shift=0;(1u<<v->shift)!=v->block_size;)++v->shift;
 uint64_t data=(uint64_t)clusters<<v->shift,room=bytes-meta*bps;
 v->bytes=data<room?data:room;
 return 0;
}
/* Next cluster after c: 0 at the end of the chain. */
static int next_cluster(struct ns_hfs *v,uint32_t c,uint32_t *next){
 if(c-2>=v->blocks)return NS_FORMAT;
 uint64_t at=(uint64_t)c*4,window=at&~(uint64_t)(FAT_WINDOW-1);
 if(window!=v->fat_window){
  uint64_t n=v->fat_bytes-window;if(n>FAT_WINDOW)n=FAT_WINDOW;
  v->fat_window=UINT64_MAX;
  int rc=v->read(v->opaque,v->fat_offset+window,v->ext_node,(uint32_t)n);if(rc)return rc;
  v->fat_window=window;
 }
 uint32_t e=le32(v->ext_node+(at-window))&0x0fffffffu;
 if(e>=0x0ffffff8u){*next=0;return 0;}
 if(e-2>=v->blocks)return NS_FORMAT;   /* free, bad or out of range */
 *next=e;return 0;
}
/* Follow a whole chain: its length, and its first eight fragments as extents. */
static int chain(struct ns_hfs *v,uint32_t first,struct ns_fork *f){
 uint32_t c=first,last=0,n=0;int k=-1,full=0;
 while(c){
  if(++n>v->blocks)return NS_FORMAT;   /* a loop */
  if(!full){
   if(k>=0&&c==last+1)++f->extent[k].count;
   else if(k<7)f->extent[++k]=(struct ns_extent){c-2,1};
   else full=1;
  }
  last=c;int rc=next_cluster(v,c,&c);if(rc)return rc;
 }
 f->blocks=n;return 0;
}
int ns_fat_extent(struct ns_hfs *v,const struct ns_fork *f,uint32_t logical,struct ns_extent *e){
 if(logical>=f->blocks)return NS_FORMAT;
 uint32_t at=0,c=0;
 for(unsigned k=0;k<8&&f->extent[k].count;++k){at+=f->extent[k].count;c=f->extent[k].start+f->extent[k].count+1;}
 if(!at||logical<at)return NS_FORMAT;
 --at;   /* c is logical cluster at: the last one the extents cover */
 if(v->walk_id==f->id&&v->walk_logical>at&&v->walk_logical<=logical){at=v->walk_logical;c=v->walk_cluster;}
 while(at<logical){int rc=next_cluster(v,c,&c);if(rc)return rc;if(!c)return NS_FORMAT;++at;}
 v->walk_id=f->id;v->walk_logical=at;v->walk_cluster=c;
 *e=(struct ns_extent){c-2,1};return 0;
}
int ns_fat_root(struct ns_hfs *v,struct ns_file *f){*f=(struct ns_file){.id=v->fat_root,.kind=1};return 0;}
static unsigned fold(unsigned c){return c>='A'&&c<='Z'?c+32:c;}
static int same(const char *a,const char *b,unsigned len){
 unsigned i=0;for(;i<len;++i)if(!a[i]||fold((unsigned char)a[i])!=fold((unsigned char)b[i]))return 0;
 return !a[i];
}
/* The 8.3 name, lower-cased where Windows' case bits say so; 0 for a non-ASCII one. */
static int short_name(const unsigned char *d,char *out){
 unsigned n=0;
 for(unsigned i=0;i<11;++i){
  if(i==8&&d[8]!=' ')out[n++]='.';
  unsigned c=d[i];if(c==' ')continue;
  if(c<32||c>126)return 0;
  if(c>='A'&&c<='Z'&&(d[12]&(i<8?8:16)))c+=32;
  out[n++]=(char)c;
 }
 out[n]=0;return n!=0;
}
/* A long name as UTF-8; 0 for one that cannot be named (control letter, lone surrogate,
 * over 255 units). */
static int long_name(const uint16_t *w,char *out){
 unsigned n=0,i=0;
 for(;w[i];++i){
  uint32_t c=w[i];
  if(i>=255||c<32||c==127)return 0;
  if(c>=0xd800&&c<0xe000){
   if(c>=0xdc00||w[i+1]<0xdc00||w[i+1]>=0xe000)return 0;
   c=0x10000+((c-0xd800)<<10)+(w[++i]-0xdc00);
  }
  n+=ns_utf8_put(out+n,c);
 }
 out[n]=0;return n!=0;
}
/* Walks a folder. With want, finds that name (either form) into out; else lists to each. */
static int scan(struct ns_hfs *v,uint32_t cluster,const char *want,unsigned len,struct ns_file *out,
                int (*each)(void *,const char *,uint32_t),void *arg){
 static const unsigned char at[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
 uint16_t wide[261];char name[NS_NAME_BYTES+32],brief[14];unsigned expect=0,sum=0,seen=0,steps=0;int ok=0;
 while(cluster){
  if(++steps>v->blocks)return NS_FORMAT;
  for(uint32_t done=0;done<v->block_size;){
   uint32_t n=v->block_size-done;if(n>4096)n=4096;
   uint64_t pos=((uint64_t)(cluster-2)<<v->shift)+done;
   if(cluster-2>=v->blocks||pos>v->bytes||n>v->bytes-pos)return NS_FORMAT;
   int rc=v->read(v->opaque,v->offset+pos,v->cat_node,n);if(rc)return rc;
   done+=n;
   for(uint32_t i=0;i<n;i+=32){const unsigned char *d=v->cat_node+i;
    if(!d[0])return want?NS_NOT_FOUND:0;
    if(++seen>FAT_DIR_ENTRIES)return NS_FORMAT;
    if(d[0]==0xe5){expect=0;ok=0;continue;}
    if((d[11]&0x3f)==0x0f){   /* long-name piece: last first, 13 UTF-16 units each */
     unsigned k=d[0]&0x1f;
     if(d[0]&0x40){ok=k>=1&&k<=20;expect=k;sum=d[13];wide[ok?k*13:0]=0;}
     else if(!ok||k!=expect||d[13]!=sum)ok=0;
     if(!ok||!k){ok=0;continue;}
     for(unsigned j=0;j<13;++j){uint32_t c=le16(d+at[j]);
      wide[(k-1)*13+j]=(uint16_t)c;
      if(!c)break;
     }
     expect=k-1;continue;
    }
    int lfn=ok&&!expect;ok=0;expect=0;
    if(d[11]&8)continue;   /* volume label */
    if(lfn){unsigned s=0;for(unsigned j=0;j<11;++j)s=(((s&1)<<7)+(s>>1)+d[j])&255;if(s!=sum)lfn=0;}
    int brief_ok=short_name(d,brief);
    if(lfn&&!long_name(wide,name))lfn=-1;
    uint32_t kind=d[11]&16?1:2,first=(le16(d+20)&0x0fffu)<<16|le16(d+26);
    if(!want){
     const char *s=lfn>0?name:lfn==0&&brief_ok?brief:0;
     if(s&&*s&&s[0]!='.'&&each(arg,s,kind))return 0;
     continue;
    }
    if(!((lfn>0&&same(name,want,len))||(brief_ok&&same(brief,want,len))))continue;
    struct ns_file f={.id=first,.kind=kind};
    if(kind==1){if(first-2>=v->blocks)return NS_FORMAT;*out=f;return 0;}
    f.fork.id=first;f.fork.size=le32(d+28);
    if(f.fork.size){
     if(!first)return NS_FORMAT;
     rc=chain(v,first,&f.fork);if(rc)return rc;
     if(f.fork.size>((uint64_t)f.fork.blocks<<v->shift))return NS_FORMAT;
    }
    *out=f;return 0;
   }
  }
  int rc=next_cluster(v,cluster,&cluster);if(rc)return rc;
 }
 return want?NS_NOT_FOUND:0;
}
int ns_fat_lookup(struct ns_hfs *v,const struct ns_file *dir,const char *name,unsigned len,struct ns_file *out){
 return scan(v,dir->id,name,len,out,0,0);
}
int ns_fat_list(struct ns_hfs *v,const struct ns_file *dir,int (*each)(void *,const char *,uint32_t),void *arg){
 return scan(v,dir->id,0,0,0,each,arg);
}
