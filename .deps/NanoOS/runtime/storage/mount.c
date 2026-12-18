#include "mount.h"
#define BLOCKS ns_geo.blocks
/* Set from the context header: the blocks past it belong to VFL, outside SFTL space. */
#define DATA_BLOCKS ns_geo.data_blocks
struct ns_probe ns_probe;
static int later(uint32_t g,uint32_t k,uint32_t og,uint32_t ok){return g>og||(g==og&&k>ok);}
static int expired(struct ns_mount *m){return m->io.usec&&m->io.usec(m->io.opaque)-m->start>=m->budget;}
static uint32_t now(struct ns_mount *m){return m->io.usec?m->io.usec(m->io.opaque):0;}
/* count = sectors transferred (records past it are not compared). */
static int erased(const uint32_t *p,const uint32_t *r,unsigned count){
 for(unsigned i=0;i<count*4u;++i)if(r[i]!=0xffffffffu)return 0;
 for(unsigned i=0;i<count*1024u;++i)if(p[i]!=0xffffffffu)return 0;
 return 1;
}
/* Return1 ONLY for completely transferred all-FF bytes/records, never for a
 * timeout or an arbitrary device error. Non-erased errored data is rejected. */
static int read_sectors(struct ns_mount *m,uint32_t ce,uint32_t row,unsigned count){
 if(expired(m))return NS_TIMEOUT;
 ++m->reads;
 int rc;
 for(unsigned t=0;;++t){
  rc=m->io.direct?m->io.direct(m->io.opaque,ce,row,count,m->page,m->record)
                 :m->io.inspect(m->io.opaque,ce,row,m->page,m->record);
  m->array_error=rc==-2;
  if(rc==0||rc==-2){if(erased(m->page,m->record,count)){++m->erased;return 1;}if(!rc)return 0;}
  if(ns_geo.pages<=128u||t)break;
  ++ns_probe.retried;
 }
 if(ns_geo.pages>128u&&!ns_probe.fault){
  ns_probe.fault=1;ns_probe.ce=ce;ns_probe.row=row;ns_probe.count=count;ns_probe.fault_rc=rc;
 }
 ++m->errors;return NS_IO;
}
static int read_page(struct ns_mount *m,uint32_t ce,uint32_t row){return read_sectors(m,ce,row,4);}
static uint32_t popcount(uint32_t v){uint32_t n=0;for(unsigned k=0;k<4;++k)n+=(v>>k)&1u;return n;}
static uint32_t row_for(uint32_t block,uint32_t bank,uint32_t page){return (bank%2u)<<19|block<<ns_geo.page_bits|page;}
/* One sector only: 1064 two-byte bank entries fit in sector 0, and this part fails the
 * four-sector read of a context page (tester report, build 1) though every one-sector read works. */
static int ctx_read(struct ns_mount *m,unsigned b,unsigned p){
 int rc=0;
 for(unsigned t=0;t<2;++t){
  if(expired(m))return NS_TIMEOUT;
  for(unsigned i=0;i<16;++i)m->record[i]=0xffffffffu;
  ++m->reads;++ns_probe.reads;rc=m->io.context(m->io.opaque,b,p,1,1,m->page,m->record);
  if(!rc)break;
 }
 return rc;
}
static int ctx_bad(unsigned p,unsigned why,uint32_t word){
 ns_probe.fail_page=p;ns_probe.fail_why=why;ns_probe.fail_word=word;return NS_INCOMPLETE;
}
/* Both rules below are RetailOS 1.1.2's own (PPN VFL, read from a memory dump):
 * - A bank entry with the top bit set is not a data block: bffe factory bad, bffd went bad in
 *   use, bff0 spare, bff1 context, others special. Everything else is usable.
 * - Header halfwords 6 and 7 are sizes: blocks the FTL uses, blocks VFL has. They depend on the
 *   part's bad blocks and change when the disk is reformatted; only FTL <= VFL is required. */
static int usable(uint32_t v){return !(v&0x8000u);}
static int sizes_ok(uint32_t w){uint32_t ftl=w&65535u,vfl=w>>16;return ftl>=16u&&ftl<=vfl&&vfl<=BLOCKS;}
/* The context block is a log. Pages 0-5 are the body: header, four bank masks, header. Later
 * updates append a bank's new mask and/or a header; the newest page of each bank and
 * the newest header win.
 * last = last header page. body_only stops after page 5. Generations count down. */
static int ctx_load(struct ns_mount *m,unsigned b,unsigned last,int body_only){
 uint32_t rootgen=0,size=0;
 if(last<5)return ctx_bad(last,5,last);
 for(unsigned x=0;x<BLOCKS;++x)m->mask[x]=15;
 for(unsigned p=0;p<=(body_only?5u:last);++p){
  int rc=ctx_read(m,b,p);if(rc==NS_TIMEOUT)return rc;
  if(rc)return ctx_bad(p,1,(uint32_t)rc);
  uint32_t tag=m->record[0];
  if(!p)rootgen=m->record[1];
  if(p<6){
   if(tag!=(p==0||p==5?0x00ffff20u:0x20u|((p-1u)<<8)))return ctx_bad(p,2,tag);
   if(m->record[1]!=rootgen-p)return ctx_bad(p,3,m->record[1]);
  }
  if(tag==0x00ffff20u){
   uint32_t w=m->page[3];
   if(!sizes_ok(w))return ctx_bad(p,4,w);
   if(!p)ns_probe.hdr_first=w;
   if(w!=size){ns_probe.hdr_page=p;ns_probe.hdr_word=size=w;}
  }else if((tag&0xfffffcffu)==0x20u){
   unsigned bit=1u<<((tag>>8)&3u);
   for(unsigned x=0;x<BLOCKS;++x){
    uint32_t v=(m->page[x/2]>>((x&1u)*16))&65535u;
    uint8_t n=(uint8_t)(usable(v)?m->mask[x]|bit:m->mask[x]&~bit);
    if(n!=m->mask[x]){if(p>5)++ns_probe.mask_diff;m->mask[x]=n;}
   }
  }else ++ns_probe.odd;
  m->context_gen=m->record[1];
 }
 ns_geo.data_blocks=size&65535u;m->context_block=b;
 return 0;
}
static int ctx_body_only;
static int context_big(struct ns_mount *m){
 struct ns_probe *q=&ns_probe;for(unsigned i=0;i<sizeof *q;++i)((unsigned char *)q)[i]=0;
 q->active=1;
 struct {uint32_t b,last,gen;} c[8];unsigned nc=0;
 unsigned low=BLOCKS>32u?BLOCKS-32u:0u;
 for(unsigned b=BLOCKS;b-->low;){
  unsigned written=0,last=0;uint32_t tag0=0,gen=0;int is_ctx=0;char log[49]={0};
  for(unsigned p=0;p<ns_geo.pages;++p){
   int rc=ctx_read(m,b,p);if(rc==NS_TIMEOUT)return rc;
   if(rc||(m->record[0]==0xffffffffu&&m->record[1]==0xffffffffu))break;
   uint32_t tag=m->record[0];written=p+1;
   if(!p){tag0=tag;is_ctx=tag==0x00ffff20u;}
   if(!is_ctx)break;
   if(tag==0x00ffff20u){last=p;gen=m->record[1];}
   if(p<48)log[p]=tag==0x00ffff20u?'H':(tag&0xfffffcffu)==0x20u?(char)('0'+((tag>>8)&3u)):'?';
  }
  if(!written)continue;
  if(q->blocks_seen<NS_PROBE_MAX)q->b[q->blocks_seen]=(struct ns_probe_block){(uint16_t)b,(uint16_t)written,tag0};
  ++q->blocks_seen;
  if(is_ctx&&nc<8){
   if(!nc||gen<c[0].gen)for(unsigned i=0;i<49;++i)q->log[i]=log[i];
   unsigned i=nc++;for(;i&&c[i-1].gen>gen;--i)c[i]=c[i-1];   /* newest (lowest) first */
   c[i].b=b;c[i].last=last;c[i].gen=gen;
  }
 }
 for(unsigned i=0;i<nc;++i){
  q->mask_diff=q->odd=q->hdr_page=q->hdr_first=q->hdr_word=0;
  int rc=ctx_load(m,c[i].b,c[i].last,ctx_body_only);if(rc==NS_TIMEOUT)return rc;
  if(!rc){q->pick_block=c[i].b;q->pick_last=c[i].last;q->pick_gen=m->context_gen;return 0;}
 }
 return NS_INCOMPLETE;
}
/* Keep the first failure after the context stage, and how the failing page reads at each size. */
static void snap(struct ns_mount *m){
 struct ns_probe *q=&ns_probe;if(!q->active||q->snapped)return;
 q->snapped=1;
 if(q->fault&&m->io.direct)for(unsigned n=1;n<=4;++n)
  q->by_count[n-1]=(int8_t)m->io.direct(m->io.opaque,q->ce,q->row,n,m->page,m->record);
 for(unsigned i=0;i<16;++i)q->rec[i]=m->record[i];
 for(unsigned i=0;i<4;++i)q->data[i]=m->page[i];
}
static int context(struct ns_mount *m){
 if(ns_geo.pages>128u)return context_big(m);
 uint32_t block[2]={0,0},generation[2]={0,0};unsigned count=0;
 for(unsigned b=BLOCKS-2u;b<=BLOCKS-1u;++b){
  if(expired(m))return NS_TIMEOUT;
  ++m->reads;int rc=m->io.context(m->io.opaque,b,5,1,4,m->page,m->record);
  if(rc||m->record[0]!=0x00ffff20u)continue;
  block[count]=b;generation[count++]=m->record[1];
 }
 if(count==2&&generation[1]<generation[0]){
  uint32_t t=block[0];block[0]=block[1];block[1]=t;
  t=generation[0];generation[0]=generation[1];generation[1]=t;
 }
 for(unsigned attempt=0;attempt<count;++attempt){
  uint32_t rootgen=generation[attempt]+5u,size=0;int good=1;
  for(unsigned b=0;b<BLOCKS;++b)m->mask[b]=15;
  for(unsigned p=0;p<6;++p){
   if(expired(m))return NS_TIMEOUT;
   ++m->reads;int rc=m->io.context(m->io.opaque,block[attempt],p,1,4,m->page,m->record);
   uint32_t tag=p==0||p==5?0x00ffff20u:0x20u|((p-1u)<<8);
   if(rc||m->record[0]!=tag||m->record[1]!=rootgen-p){good=0;break;}
   if(!p)size=m->page[3];
   if((p==0||p==5)&&(!sizes_ok(m->page[3])||m->page[3]!=size)){good=0;break;}
   if(p>=1&&p<=4)for(unsigned b=0;b<BLOCKS;++b){
    uint32_t s=(m->page[b/2]>>((b&1u)*16))&65535u;
    if(!usable(s))m->mask[b]&=(uint8_t)~(1u<<(p-1));
   }
  }
  if(good){ns_geo.data_blocks=size&65535u;m->context_block=block[attempt];m->context_gen=generation[attempt];return 0;}
 }
 return NS_INCOMPLETE;
}
static void candidate(struct ns_mount *m,uint32_t block,const uint32_t *r){
 if((r[0]&65535u)!=0x011fu||r[1]==0xffffffffu)return;
 for(unsigned i=0;i<m->roots;++i)if(m->candidate[i].block==block)return;
 unsigned pos=0;
 while(pos<m->roots&&!later(r[1],r[0]>>16,m->candidate[pos].gen,m->candidate[pos].key))++pos;
 if(pos==8)return;
 if(m->roots<8)++m->roots;
 for(unsigned i=m->roots-1;i>pos;--i)m->candidate[i]=m->candidate[i-1];
 m->candidate[pos]=(struct ns_root){block,r[1],r[0]>>16};
}
/* survey_sectors=1 reads only sector 0 of each first page. Its record still names a
 * checkpoint root, and first_gen comes from record 0 instead of the newest of the four.
 * That only differs for a first page the checkpoint caught mid-write, i.e. the block open
 * at checkpoint time, which the checkpoint itself marks state 4 and replay() reads fully. */
static int survey(struct ns_mount *m){
 unsigned cnt=m->io.direct&&m->io.survey_sectors>=1u&&m->io.survey_sectors<=4u?m->io.survey_sectors:4u;
 for(unsigned b=0;b<DATA_BLOCKS;++b){m->first_gen[b]=m->first_key[b]=0;
  for(unsigned bank=0;bank<4;++bank){if(!(m->mask[b]&(1u<<bank)))continue;
   int rc=read_sectors(m,bank/2,row_for(b,bank,0),cnt);
   if(rc==NS_TIMEOUT)return rc;
   /* A bad or unreadable usable-bank first page cannot be silently skipped. */
   if(rc<0){
    if(rc==NS_IO&&m->recovery_enabled&&m->array_error){m->deferred[b]=1;continue;}
    m->detail=b;return rc;
   }if(rc==1){if(!m->recovery_enabled)break;continue;}
   int partial=0;
   for(unsigned k=0;k<cnt;++k){const uint32_t *r=m->record+k*4;
    if(r[0]==0xffffffffu&&r[1]==0xffffffffu&&r[2]==0xffffffffu&&r[3]==0xffffffffu)partial=1;
   }
   if(partial){if(!m->recovery_enabled){m->detail=b;return NS_FORMAT;}m->deferred[b]=1;}
   for(unsigned k=0;k<cnt;++k){const uint32_t *r=m->record+k*4;unsigned type=r[0]&255u;
    if(type!=1&&type!=2&&type!=0x1f)m->deferred[b]|=2;
   }
   candidate(m,b,m->record);
   for(unsigned k=0;k<cnt;++k){const uint32_t *r=m->record+k*4;unsigned type=r[0]&255u;
    if(type==1||type==2){if(r[1]==0xffffffffu||r[3]>r[1])return NS_FORMAT;
     if(later(r[1],r[0]>>16,m->first_gen[b],m->first_key[b])){m->first_gen[b]=r[1];m->first_key[b]=r[0]>>16;}}
   }
   if(!m->recovery_enabled)break;
  }
 }
 return m->roots?0:NS_INCOMPLETE;
}
static int cp_record(const uint32_t *r,uint32_t gen,uint32_t key,unsigned section){
 return (r[0]&65535u)==(0x1fu|(section<<8))&&r[1]==gen&&(r[0]>>16)==key;
}
static int load_root(struct ns_mount *m,struct ns_root root,struct ns_run *runs,uint32_t nr,
                     struct ns_update *updates,uint32_t nu){
 static const uint8_t section48[48]={1,1,1,1,2,2,2,2,3,3,3,3,3,3,3,3,
  5,5,5,5,5,5,5,5,5,5,5,5,6,6,6,6,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4};
 /* 256-page chips (1064 x 256 part): header v1, 40 checkpoint sectors. */
 static const uint8_t section40[40]={1,1,1,1,2,2,2,2,3,3,3,3,
  5,5,5,5,5,5,5,5,6,6,6,6,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4};
 const int big=ns_geo.pages>128u;const uint8_t *section=big?section40:section48;
 const unsigned NSEC=big?40u:48u,ST_END=big?12u:16u,TREE=big?24u:32u,VER=big?1u:2u;
 uint32_t gen=root.gen,key=root.key,index=0;int empty_tree=0;
 int rc=ns_sftl_init(&m->map,DATA_BLOCKS,1,m->mask,runs,nr,updates,nu,gen,key);if(rc)return rc;
 for(unsigned b=0;b<BLOCKS;++b)m->states[b]=255;
 m->tree_nodes=0;
 m->root=root.block;
 m->open_count=0;m->open_block=0xffffffffu;
 /* The tree section can run past the fixed layout when the disk is fragmented (after a
  * large copy): keep reading tree sectors while they continue this checkpoint's gen/key. */
 int done=0;
 for(unsigned p=0;!done&&p<ns_geo.pages;++p)for(unsigned bank=0;bank<4&&!done;++bank){
  if(!(m->mask[root.block]&(1u<<bank)))continue;
  rc=read_page(m,bank/2,row_for(root.block,bank,p));
  if(rc){if(index>=NSEC){done=1;break;}m->detail=0x56000000u|index<<8|p;return rc<0?rc:NS_FORMAT;}
  for(unsigned k=0;k<4&&!done;++k,++index){const uint32_t *r=m->record+k*4,*data=m->page+k*1024;
   unsigned sec=index<NSEC?section[index]:4u;
   if(!cp_record(r,gen,key,sec)){if(index>=NSEC){done=1;break;}m->detail=0x50000000u|index<<8|sec;return NS_FORMAT;}
   if(index==0){
    for(unsigned j=0;j<16;++j)m->base_head[j]=data[j];
    if(data[0]!=VER||data[1]!=root.block||data[2]>=DATA_BLOCKS){m->detail=0x51000000u;return NS_FORMAT;}
   }
   if(index>=8&&index<ST_END){unsigned first=(index-8)*512;
    for(unsigned j=0;j<512&&first+j<DATA_BLOCKS;++j){
     uint32_t state=data[j*2]&255u;if(state>9){m->detail=0x52000000u|(first+j);return NS_FORMAT;}m->states[first+j]=(uint8_t)state;
     if(first+j==root.block)for(unsigned q=0;q<2;++q)m->root_state_words[q]=data[j*2+q];
     if(first+j==m->base_head[2])for(unsigned q=0;q<2;++q)m->hint_state_words[q]=data[j*2+q];
    }
   }
   if(index>=TREE){
    if(data[0]==0xffffffffu&&data[1]==0xffffffffu)empty_tree=1;
    else {if(empty_tree){m->detail=0x57000000u|index;return NS_FORMAT;}rc=ns_sftl_node(&m->map,data);if(rc){m->detail=0x55000000u|index;return rc;}++m->tree_nodes;}
   }
   if(key==65535u){key=0;++gen;}else ++key;
  }
 }
 m->cp_sectors=index;
 if(index<NSEC||!m->tree_nodes){m->detail=0x53000000u|index<<8|m->tree_nodes;return NS_FORMAT;}
 m->map.checkpoint_generation=gen;m->map.checkpoint_key=key;
 /* Threshold is the final checkpoint record, not the next write position. */
 if(!key){--m->map.checkpoint_generation;m->map.checkpoint_key=65535;}else --m->map.checkpoint_key;
 uint32_t end=0;for(unsigned i=0;i<m->map.nruns;++i){uint32_t e=m->map.runs[i].lba+m->map.runs[i].count;if(e>end)end=e;}
 if(!end||end>0x400000u){m->detail=0x54000000u;return NS_FORMAT;}
 m->map.sectors=end;
 rc=ns_sftl_finish(&m->map);
 if(rc){m->detail=0x20000000u;return rc;}
 /* Survey array errors may only belong to a truly unreferenced READY.
  * Do not turn an error in an existing checkpoint or asset block into a hole. */
 for(unsigned b=0;b<DATA_BLOCKS;++b)if(m->deferred[b]){
  if((m->deferred[b]&1u)&&ns_sftl_ready_block(&m->map,b,m->states[b]))return NS_IO;
  if((m->deferred[b]&2u)&&m->states[b]==1){if(!m->recovery_enabled)return NS_FORMAT;}
  else m->deferred[b]&=1u;
 }
 /* run44: base word2 names another state7 block, not open data. There
  * are two state4 blocks; replay must scan all of them. The serialized
  * header hint is diagnostic only and must never narrow the replay set. */
 m->open_block=0xffffffffu;m->open_count=0;
 for(unsigned b=0;b<DATA_BLOCKS;++b)if(m->states[b]==4){
  if(!m->open_count)m->open_block=b;
  ++m->open_count;
 }
 if(m->states[root.block]!=7){
  m->detail=0x10000000u|((uint32_t)m->states[root.block]<<8)|m->states[m->base_head[2]];
  m->map.ready=0;return NS_FORMAT;
 }
 return 0;
}
static int drop_tail(struct ns_mount *m,unsigned b,unsigned bank,unsigned page){
 if(!m->recovery_enabled||m->states[b]!=1||m->recovered_pages)return NS_IO;
 /* This check runs before this block's replay entries are inserted. A later
  * tail is allowed to have a valid replay prefix, so inspect base runs only. */
 for(unsigned i=0;i<m->map.nruns;++i)if(m->map.runs[i].vba!=0x7fffffu&&(m->map.runs[i].vba>>ns_geo.vshift)==b)return NS_IO;
 m->recovered_pages=1;m->quarantine_block=b;m->bad_ce=bank/2;m->bad_row=row_for(b,bank,page);m->deferred[b]=1;return 0;
}
static int page_records(struct ns_mount *m,unsigned p,int *partial){
 int bad=0;*partial=0;
 for(unsigned k=0;k<4;++k){const uint32_t *r=m->record+k*4;unsigned type=r[0]&255u;
  if(r[0]==0xffffffffu&&r[1]==0xffffffffu&&r[2]==0xffffffffu&&r[3]==0xffffffffu)*partial=1;
  if(type==0x1c){if(p!=ns_geo.pages-1u)bad=1;continue;}
  if((type!=1&&type!=2)||r[1]==0xffffffffu||r[3]>r[1]||r[2]>=0x400000u)bad=1;
 }
 return bad?NS_FORMAT:0;
}
static int replay(struct ns_mount *m){
 uint32_t cpgen=m->map.checkpoint_generation,cpkey=m->map.checkpoint_key;
 /* A block the firmware reused after the checkpoint (garbage collected after a big copy
  * from a Mac, before RetailOS wrote its next checkpoint) still has its checkpoint-time
  * state. Its newer pages replay like any other; the map is then read-only, so nothing
  * writes on top of a state this code does not model. A former checkpoint block (state 7)
  * that now holds newer data pages is the same case: RetailOS rotated its checkpoint and
  * garbage-collected the old one, and the device was restarted into NanoOS before the next
  * checkpoint (seen on hardware as "mount rc -8", Arcade "No games" until a reboot). Its
  * data records replay like any reused block; a checkpoint record in it, a torn page or a
  * hole still fails in page_records/the hole check. Only the root block stays fatal. */
 unsigned reused=0;
 for(unsigned b=0;b<DATA_BLOCKS;++b){
  int newer=later(m->first_gen[b],m->first_key[b],cpgen,cpkey);
  if(m->states[b]!=4&&!newer&&!m->deferred[b])continue;
  if(m->states[b]!=4&&m->states[b]!=1){
   if(!newer||m->deferred[b]||(m->states[b]==7&&b==m->root)){m->detail=0x60000000u|((uint32_t)m->states[b]<<16)|((uint32_t)m->deferred[b]<<12)|b;return NS_INCOMPLETE;}
   if(!reused++)m->reused_block=b|((uint32_t)m->states[b]<<16);
  }
  int hole=0,have=0;
  for(unsigned p=0;p<ns_geo.pages;++p)for(unsigned bank=0;bank<4;++bank){if(!(m->mask[b]&(1u<<bank)))continue;
   m->detail=0x30000000u|(b<<9)|(p<<2)|bank;
   /* Past the block's first erased page every page must be erased too. Pages are
    * programmed whole, so proving that needs only sector 0 and its record: a quarter of
    * the transfer. A programmed sector 0 there still fails the mount as before. */
   int rc=read_sectors(m,bank/2,row_for(b,bank,p),hole&&m->io.direct?1u:4u);
   if(rc<0){if(rc==NS_IO&&m->array_error&&!hole&&!drop_tail(m,b,bank,p)){hole=1;continue;}return rc;}
   ++m->replay_pages;
   if(rc==1){hole=1;continue;}
   if(hole){m->detail=b;return NS_FORMAT;}
   int partial=0;rc=page_records(m,p,&partial);
   if(rc){if(partial&&!drop_tail(m,b,bank,p)){hole=1;continue;}return rc;}
   for(unsigned k=0;k<4;++k){const uint32_t *r=m->record+k*4;unsigned type=r[0]&255u;
    m->detail=0x40000000u|(b<<11)|(p<<4)|(bank<<2)|k;
    if(type==0x1c){if(p!=ns_geo.pages-1u)return NS_FORMAT;continue;}
    if(type!=1&&type!=2)return NS_FORMAT;
    if(later(r[1],r[0]>>16,cpgen,cpkey))have=1;
    unsigned n=popcount(m->mask[b]),slot=0;for(unsigned q=0;q<bank;++q)slot+=(m->mask[b]>>q)&1u;
    uint32_t vba=(b<<ns_geo.vshift)+p*n*4u+slot*4u+k;
    rc=ns_sftl_replay(&m->map,vba,r);if(rc)return rc;
   }
  }
  if(newer&&!have&&m->quarantine_block!=b)return NS_INCOMPLETE;
 }
 int rc=ns_sftl_finish(&m->map);if(!rc&&m->recovered_pages){m->states[m->quarantine_block]=9;m->map.read_only=1;}
 if(!rc&&reused)m->map.read_only=1;
 return rc;
}
static int mount_n31(struct ns_mount *m,const struct ns_mount_io *io,uint8_t *mask,
 uint8_t *states,uint32_t *fg,uint32_t *fk,uint32_t *data,uint32_t *record,
 struct ns_run *runs,uint32_t nr,struct ns_update *updates,uint32_t nu,uint32_t budget,int recover){
 if(!m)return NS_ARGUMENT;
 *m=(struct ns_mount){.ready_block=0xffffffffu,.quarantine_block=0xffffffffu,.recovery_enabled=(uint32_t)recover};
 if(!io||!io->inspect||!io->context||!mask||!states||!fg||!fk||!data||!record||!runs||!nr||!budget)return NS_ARGUMENT;
 m->io=*io;m->mask=mask;m->states=states;m->first_gen=fg;m->first_key=fk;m->page=data;m->record=record;m->blocks=BLOCKS;m->budget=budget;
 m->start=io->usec?io->usec(io->opaque):0;m->stage=1;
 uint32_t t=m->start;
#define LAP(i) do{uint32_t n_=now(m);m->stage_us[i]=n_-t;t=n_;}while(0)
 int rc=context(m);LAP(0);if(rc)goto bad;
 m->stage=2;rc=survey(m);LAP(1);if(rc)goto bad;
 m->stage=3;rc=NS_INCOMPLETE;
 for(unsigned i=0;i<m->roots;++i){rc=load_root(m,m->candidate[i],runs,nr,updates,nu);m->root_index=i;if(!rc)break;
  if(!i){m->root_fail_rc=(uint32_t)rc;m->root_fail_detail=m->detail;snap(m);}if(rc==NS_TIMEOUT||rc==NS_IO)break;}
 LAP(2);if(rc)goto bad;
 m->stage=4;rc=replay(m);LAP(3);if(rc)goto bad;
 for(unsigned b=1;b<DATA_BLOCKS;++b)if(!ns_sftl_ready_block(&m->map,b,m->states[b])){m->ready_block=b;break;}
 LAP(4);m->stage_us[5]=t-m->start;
 /* The write path is verified for the 2084-block layout only. */
 if(DATA_BLOCKS!=2084u)m->map.read_only=1;
 m->stage=5;m->detail=0;return 0;
 bad:if(m->stage>1)snap(m);
 m->stage_us[5]=now(m)-m->start;m->map.ready=0;return rc;
#undef LAP
}
/* 256-page part: if the mount fails with masks or sizes that the log changed, try the body's. */
static int mount_either(struct ns_mount *m,const struct ns_mount_io *io,uint8_t *mask,
 uint8_t *states,uint32_t *fg,uint32_t *fk,uint32_t *data,uint32_t *record,
 struct ns_run *runs,uint32_t nr,struct ns_update *updates,uint32_t nu,uint32_t budget,int recover){
 ctx_body_only=0;
 int rc=mount_n31(m,io,mask,states,fg,fk,data,record,runs,nr,updates,nu,budget,recover);
 if(!rc||rc==NS_TIMEOUT||rc==NS_ARGUMENT||ns_geo.pages<=128u||m->stage<2||
    (!ns_probe.mask_diff&&ns_probe.hdr_word==ns_probe.hdr_first))return rc;
 uint32_t stage=m->stage,detail=m->detail,used=m->stage_us[5];
 if(used>=budget)return rc;
 ctx_body_only=1;
 int rc2=mount_n31(m,io,mask,states,fg,fk,data,record,runs,nr,updates,nu,budget-used,recover);
 ctx_body_only=0;
 ns_probe.first_rc=rc;ns_probe.first_stage=stage;ns_probe.first_detail=detail;
 return rc2?rc:0;
}
int ns_mount_n31(struct ns_mount *m,const struct ns_mount_io *io,uint8_t *mask,uint8_t *states,uint32_t *fg,uint32_t *fk,uint32_t *data,uint32_t *record,struct ns_run *runs,uint32_t nr,struct ns_update *updates,uint32_t nu,uint32_t budget){
 return mount_either(m,io,mask,states,fg,fk,data,record,runs,nr,updates,nu,budget,0);
}
int ns_mount_n31_recover(struct ns_mount *m,const struct ns_mount_io *io,uint8_t *mask,uint8_t *states,uint32_t *fg,uint32_t *fk,uint32_t *data,uint32_t *record,struct ns_run *runs,uint32_t nr,struct ns_update *updates,uint32_t nu,uint32_t budget){
 return mount_either(m,io,mask,states,fg,fk,data,record,runs,nr,updates,nu,budget,1);
}
int ns_mount_page_read(void *opaque,uint32_t ce,uint32_t row,void *out,uint32_t *record){
 struct ns_mount *m=opaque;
 int rc=m->io.direct&&!((uintptr_t)out&31u)?m->io.direct(m->io.opaque,ce,row,4,out,record)
                                           :m->io.inspect(m->io.opaque,ce,row,out,record);
 return rc?NS_IO:0;
}
