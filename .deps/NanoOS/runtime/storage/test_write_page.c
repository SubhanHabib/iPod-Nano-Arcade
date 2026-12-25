/* ns_game_write_page (sdk/src/storage/game.c) on the flash model of test_append.c:
 *   cc -std=gnu11 -g -fsanitize=address,undefined -I. -I../../sdk/src/storage test_write_page.c \
 *      ../../sdk/src/storage/{game,save}.c {sftl,disk,mount,handoff,hfs,fat,partition,write,reclaim,append,collect}.c */
#include "game.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint32_t media[3][4][128][4112];
struct source {unsigned programs,fail_at,corrupt_at;uint32_t ticks;};
static uint32_t usec(void *p){struct source *s=p;return s->ticks+=10;}
static int inspect(void *p,uint32_t ce,uint32_t row,void *data,uint32_t *r){
 (void)p;unsigned block=((row>>7)&4095)-7,bank=ce*2+(row>>19),page=row&127;
 assert(block<3&&bank<4);memcpy(data,media[block][bank][page],16384);memcpy(r,media[block][bank][page]+4096,64);
 return r[0]==0xffffffffu?-2:0;
}
static int program(void *p,uint32_t ce,uint32_t row,const void *data,const uint32_t *r){
 struct source *s=p;unsigned block=((row>>7)&4095)-7,bank=ce*2+(row>>19),page=row&127;
 assert(block<3&&bank<4);for(unsigned i=0;i<4112;++i)assert(media[block][bank][page][i]==0xffffffffu);
 if(++s->programs==s->fail_at)return -1;
 memcpy(media[block][bank][page],data,16384);memcpy(media[block][bank][page]+4096,r,64);
 if(s->programs==s->corrupt_at)media[block][bank][page][5]^=1;
 return 0;
}
static struct ns_game g;static struct ns_file f;static struct source s;
static struct ns_append seed;static struct ns_writer sw;
static uint32_t st[4096],sr[16],sc[4096],scr[16],data[4096];static uint8_t leases[10];
/* the file's sectors 0..3 are at disk sectors 4..7 and its sectors 4..7 at 0..3 */
static const unsigned lba_of[8]={4,5,6,7,0,1,2,3};
static uint32_t epoch_of(unsigned lba){return 1+lba;}
static void setup(void){
 memset(&g,0,sizeof g);memset(media,255,sizeof media);memset(leases,0,sizeof leases);s=(struct source){0};
 memset(g.states,9,sizeof g.states);memset(g.mask,15,10);g.states[7]=g.states[8]=g.states[9]=1;
 struct ns_sftl *m=&g.mount.map;
 assert(!ns_sftl_init(m,10,8,g.mask,g.runs,64,g.updates,64,9,65530));
 uint32_t node[1024];memset(node,255,sizeof node);node[0]=0;node[1]=0xfffffff0;node[2]=0x7fffff;node[3]=8;
 assert(!ns_sftl_node(m,node)&&!ns_sftl_finish(m));
 g.io=(struct ns_write_io){&s,inspect,program,0,usec,0};g.budget_us=1000000;
 assert(!ns_append_open(&seed,&sw,m,g.states,leases,sizeof leases,&g.io,st,sr,sc,scr,1000000,2));
 for(unsigned p=0;p<2;++p){uint32_t l[4],e[4];
  for(unsigned k=0;k<4;++k){l[k]=p*4+k;e[k]=epoch_of(l[k]);for(unsigned i=0;i<1024;++i)data[k*1024+i]=l[k]<<16|i;}
  assert(!ns_append_page(&seed,l,e,data));}
 for(unsigned b=0;b<10;++b)if(leases[b]==10)g.states[b]=9;       /* used before this mount */
 assert(!ns_disk_init(&g.disk,m,inspect,&s,g.cache,g.cache_record)&&!ns_disk_set_cache(&g.disk,g.cache,g.cache_record,16));
 g.fs=(struct ns_hfs){.opaque=&g,.bytes=8*4096,.block_size=4096,.blocks=8,.shift=12,.mounted=1};
 f=(struct ns_file){.id=20,.kind=2,.fork={.size=8*4096,.blocks=8,.id=20,.extent={{4,4},{0,4}}}};
 g.mounted=1;s.programs=0;
}
static uint32_t model[8];
static void check(void){for(unsigned i=0;i<8;++i){uint32_t w[1024];ns_disk_invalidate(&g.disk);
 assert(!ns_disk_read(&g.disk,lba_of[i],w));assert(g.disk.last_rec[3]==epoch_of(lba_of[i]));
 for(unsigned k=0;k<1024;++k)assert(w[k]==(model[i]?model[i]+k:(lba_of[i]<<16|k)));}}
static int put(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t v){
 uint32_t q[4]={a,b,c,d};for(unsigned k=0;k<4;++k)for(unsigned i=0;i<1024;++i)data[k*1024+i]=v+(k<<16)+i;
 int rc=ns_game_write_page(&g,&f,q,data);if(!rc)for(unsigned k=0;k<4;++k)model[q[k]]=v+(k<<16);return rc;}
int main(void){
 setup();check();
 /* any four sectors, in any order, across both extents; the others and the epochs stay */
 assert(!put(0,1,2,3,0x10000000));check();
 assert(!put(7,2,4,1,0x20000000));check();
 for(unsigned n=0;n<200;++n){assert(!put(n%8,(n+3)%8,(n+5)%8,(n+6)%8,0x30000000+(n<<20)));if(n%20==0)check();}
 check();assert(s.programs==202);
 /* until the blocks are full: refused, and everything already written still reads */
 int rc=0;unsigned n=0;while(!(rc=put(0,1,2,3,0x50000000+(n<<18))))++n;
 assert(rc==NS_SPACE&&n>100);check();
 /* bad arguments write nothing */
 memset(model,0,sizeof model);setup();
 assert(put(0,1,2,8,1)&&put(0,1,2,2,1)&&!s.programs);check();
 uint32_t q[4]={0,1,2,3};assert(ns_game_write_page(&g,&f,q,g.stage)==NS_ARGUMENT&&!s.programs);
 g.mount.recovered_pages=1;assert(put(0,1,2,3,1)==NS_NOT_READY&&!s.programs);g.mount.recovered_pages=0;
 g.mount.map.read_only=1;assert(put(0,1,2,3,1)==NS_NOT_READY&&!s.programs);g.mount.map.read_only=0;
 g.io.program=0;assert(put(0,1,2,3,1)==NS_UNSUPPORTED);g.io.program=program;check();
 /* a program that fails, or reads back wrong: reported, and no more writes */
 s.fail_at=2;assert(!put(0,1,2,3,0x60000000)&&put(4,5,6,7,1));s.fail_at=0;assert(put(4,5,6,7,1)&&s.programs==2);
 memset(model,0,sizeof model);setup();
 s.corrupt_at=1;assert(put(0,1,2,3,1));assert(put(0,1,2,3,1)&&s.programs==1);
 puts("PASS write_page MODEL: scattered sectors, epochs kept, block rotation, no space, bad arguments, read-only mounts, failed and wrong programs");
}
