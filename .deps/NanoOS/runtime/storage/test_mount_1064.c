/* 1064 x 256-page flash part, shaped like a tester's report: context log of 22 pages in block
 * 1063 (headers at 0,5,7,9 and nine more), context reads of more than one sector fail,
 * 1062 erased, 1061 = 128 written pages of another type, everything else erased. */
#include "mount.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* Order read off the build 2 photo. */
static const char LOG[]="H0123H1H3H0H1H2HHHHHHH";
static uint32_t h0=0x04240424,h16=0x04240424,h21=0x04240424,want=1060;static unsigned mark,small;
static unsigned bad_bank_update,stale_block,fail_data4,bogus_update;static uint32_t ticks;
static uint32_t clk(void *p){(void)p;return ticks+=100;}
static int ctx(void *o,unsigned b,unsigned p,unsigned view,unsigned n,void *out,uint32_t *r){
 (void)o;assert(b<1064&&b>=1032&&p<256&&view==1&&n>=1);
 if(b==1061&&p<128){memset(out,0,4096);memset(r,255,64);r[0]=0xC1050030u;r[1]=p;return 0;}
 int st=stale_block&&b==1062;
 if((b!=1063&&!st)||p>=(st?6u:22u))return -2;      /* erased: no bytes, record untouched */
 if(n>1)return -2;
 memset(out,255,16384);memset(r,255,64);uint32_t *w=out;uint16_t *v=out;
 r[1]=0xfffffff0u-p-(st?0:32);r[2]=r[3]=0;
 if(LOG[p]=='H'){r[0]=0x00ffff20u;w[3]=st||p<16?h0:p<21?h16:h21;return 0;}
 assert(!st||p<6);unsigned k=LOG[p]-'0';r[0]=0x20u|k<<8;
 for(unsigned x=0;x<1064;++x)v[x]=0;
 v[0]=0xbff0;if(mark&&k==2)v[5]=mark;                /* block 0 is never a data block on a real one */
 if(st)for(unsigned x=0;x<1064;++x)v[x]=0xbffe;
 if(bad_bank_update&&k==2&&p>5)v[2]=0xbffe;         /* bank 2 of data block 2 went bad later */
 if(bogus_update&&k==2&&p>5)v[3]=0xbffe;            /* contradicts the checkpoint block */
 return 0;
}
static const unsigned sec[40]={1,1,1,1,2,2,2,2,3,3,3,3,5,5,5,5,5,5,5,5,6,6,6,6,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4};
static int insp(void *o,uint32_t ce,uint32_t row,void *out,uint32_t *r){
 (void)o;unsigned b=(row>>8)&2047,p=row&255,bank=ce*2+(row>>19);assert(b<1060&&b&&bank<4);if(b==5&&mark)assert(bank!=2);
 uint32_t *d=out;memset(out,255,16384);memset(r,255,64);
 if(small){if(b==3)return -2;if(b==30)b=3;}
 if(b==3){unsigned f=(p*4+bank)*4;if(f>=40)return -2;
  for(unsigned k=0;k<4;++k){unsigned i=f+k;uint32_t *x=d+k*1024;memset(x,0,4096);
   r[k*4]=(100+i)<<16|sec[i]<<8|0x1f;r[k*4+1]=9;r[k*4+2]=0;
   if(!i){x[0]=1;x[1]=small?30:3;x[2]=6;}
   if(i>=8&&i<12)for(unsigned j=0;j<512;++j){unsigned q=(i-8)*512+j;x[j*2]=q==2?3:q==(small?30u:3u)||q==6?7:q==4?4:9;}
   if(i>=24){memset(x,255,4096);if(i==24){x[0]=0;x[1]=0xfffffff0u;x[2]=2*4096;x[3]=128;}}
  }return 0;}
 if(b==2){unsigned n=bad_bank_update?3:4,slot=bank;if(bad_bank_update){assert(bank!=2);if(bank==3)slot=2;}
  unsigned f=(p*n+slot)*4;if(f>=128)return -2;
  for(unsigned k=0;k<4;++k){unsigned l=f+k;r[k*4]=(l<128?l+1:1)<<16|1;r[k*4+1]=8;r[k*4+2]=l;r[k*4+3]=8;for(unsigned j=0;j<1024;++j)d[k*1024+j]=l*1000+j;}
  return 0;}
 if(b==4&&!bank&&!p){for(unsigned k=0;k<4;++k){unsigned l=3+k;r[k*4]=(200+k)<<16|1;r[k*4+1]=9;r[k*4+2]=l;r[k*4+3]=9;for(unsigned j=0;j<1024;++j)d[k*1024+j]=0xab000000u|(l*1000+j);}return 0;}
 return -2;
}
static int dir(void *o,uint32_t ce,uint32_t row,unsigned n,void *out,uint32_t *r){
 static uint32_t t[4096],q[16];int rc=insp(o,ce,row,t,q);
 if(fail_data4&&n==4&&((row>>8)&2047)==3)rc=-2;
 if(out)memcpy(out,t,n*4096u);for(unsigned i=0;i<16;++i)r[i]=i<n*4?q[i]:0xffffffffu;return rc;
}
static struct ns_mount m;static uint8_t mask[2088],st[2088];static uint32_t fg[2088],fk[2088],pg[4096] __attribute__((aligned(32))),rec[16];
static struct ns_run runs[8192];static struct ns_update up[1024];
static int go(int direct){struct ns_mount_io io={0,insp,ctx,clk,direct?dir:0,direct?1:0};assert(!ns_geometry_set(1064,256));ticks=0;
 return ns_mount_n31(&m,&io,mask,st,fg,fk,pg,rec,runs,8192,up,1024,150000000u);}
static void good(void){struct ns_disk d;uint32_t c[4096],r[16],o[1024];assert(m.map.ready&&(m.root==3||m.root==30)&&ns_geo.data_blocks==want&&m.map.sectors==128);
 assert(!ns_disk_init(&d,&m.map,ns_mount_page_read,&m,c,r));
 for(unsigned l=0;l<128;++l){assert(!ns_disk_read(&d,l,o));for(unsigned j=0;j<1024;++j)assert(o[j]==((l>=3&&l<=6)?(0xab000000u|(l*1000+j)):l*1000+j));}}
int main(int argc,char **argv){
 (void)argv;int rc=go(1);
 printf("rc %d stage %u detail %x ctx %u fail %u/%u %x\n",rc,m.stage,m.detail,m.context_block,ns_probe.fail_page,ns_probe.fail_why,ns_probe.fail_word);
 if(argc>1)return 0;
 for(int dd=0;dd<2;++dd){
  bad_bank_update=stale_block=bogus_update=0;assert(!go(dd));good();assert(m.context_block==1063&&ns_probe.pick_last==21&&!strcmp(ns_probe.log,LOG));
  stale_block=1;assert(!go(dd));good();assert(m.context_block==1063);stale_block=0;
  bad_bank_update=1;assert(!go(dd));good();assert(mask[2]==11&&ns_probe.mask_diff);bad_bank_update=0;
  bogus_update=1;rc=go(dd);assert(!rc);good();assert(ns_probe.first_rc&&mask[3]==15);bogus_update=0;
 }
 for(int dd=0;dd<2;++dd){
  /* Size cases: {first header, page 16, page 21}. The newest header decides. */
  static const struct{uint32_t a,b,c,want;}z[]={
   {0x04220422,0x04220422,0x04220422,1058},   /* the developer's iPod, as read from its memory */
   {0x04240424,0x04240424,0x04240424,1060},
   {0x04240424,0x04240063,0x04240424,1060},   /* tester: 99 on page 16, full size again later */
   {0x04240424,0x04240424,0x04240400,1024},   /* newest is smaller */
   {0x04240400,0x04240400,0x04240424,1060},   /* newest is larger */
  };
  for(unsigned i=0;i<sizeof z/sizeof *z;++i){h0=z[i].a;h16=z[i].b;h21=z[i].c;want=z[i].want;
   rc=go(dd);if(rc)printf("size %u: rc %d st %u d %x\n",i,rc,m.stage,m.detail);
   assert(!rc);good();assert(!ns_probe.first_rc&&ns_probe.hdr_first==h0);}
  /* A newest size too small for the disk fails, then the body's size is used. */
  h0=h16=0x04240424;h21=0x04240010;small=1;want=1060;rc=go(dd);assert(!rc&&ns_probe.first_rc&&m.root==30);good();small=0;
  /* FTL larger than VFL, or VFL larger than the part, is refused. */
  h0=h16=h21=0x04220424;assert(go(dd)==NS_INCOMPLETE&&ns_probe.fail_why==4);
  h0=h16=h21=0x04290424;assert(go(dd)==NS_INCOMPLETE&&ns_probe.fail_why==4);
  h0=h16=h21=0x04240424;
  /* Every top-bit entry means "not a data block" for that bank, whatever the reason. */
  static const uint16_t marks[]={0xbffe,0xbffd,0xbff0,0xbff1,0xb002,0xc104};
  for(unsigned i=0;i<sizeof marks/sizeof *marks;++i){mark=marks[i];assert(!go(dd));good();assert(mask[5]==11&&mask[0]==0);}
  mark=0;
 }
 fail_data4=1;rc=go(1);assert(rc&&ns_probe.snapped&&ns_probe.fault&&ns_probe.count==4&&ns_probe.by_count[0]==0&&ns_probe.by_count[3]==-2);
 puts("PASS 1064x256 mount: log replay, newest copy, newest size, unusable marks, fallback to body, fault report");return 0;
}
