// C1 emits screen-space primitives in PlayStation ordering-table order.
// Store their vertices in an ES 1.1 VBO and pack small indexed textures into
// RGBA atlases. Palette conversion happens once for each material in a level.
#include "ns.h"
#include "pc/gfx/pcgfx.h"
#include "pc/gfx/tex.h"
#include "globals.h"
#include "device_alloc.h"
#include <stddef.h>
#include <string.h>
#include <gl.h>
extern lid_t cur_lid;
extern const quad28_t uv_map[600];
extern page_struct texture_pages[16];
extern uint32_t pixel_5551_8888(uint16_t, int);
extern void crash_fail(void);
enum { SIDE=128, MAX_ATLASES=96, MATERIALS=4096, VERTICES=24576 };
typedef struct { GLuint id; uint32_t *rgba; unsigned x,y,row,dirty; } Atlas;
typedef struct { uint32_t eid, tag; unsigned short x,y,at,w,h; } Material;
static Atlas atlases[MAX_ATLASES];
static Material materials[MATERIALS];
static unsigned atlas_count, generation=~0u;
static GLuint vbo,back_texture;
typedef struct { float x,y,u,v; uint8_t col[4]; } Vertex;
static Vertex *vertices;
typedef struct { short atlas; unsigned short mode,start,count; } Run;
static Run *runs;
static unsigned used,run_count,sky,has_bg;
unsigned gpu_triangles,gpu_batches,gpu_frames,gpu_uploads;
static void clear_materials(void) {
    for(unsigned i=0;i<atlas_count;i++){
        glDeleteTextures(1,&atlases[i].id);
        crash_free(atlases[i].rgba);
    }
    memset(atlases,0,sizeof(atlases));
    memset(materials,0,sizeof(materials));
    atlas_count=0;
}
static void texture_setup(GLuint *id) {
    glGenTextures(1,id);
    glBindTexture(GL_TEXTURE_2D,*id);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
static unsigned place(unsigned w,unsigned h,unsigned *x,unsigned *y) {
    for(unsigned i=0;i<=atlas_count && i<MAX_ATLASES;i++){
        Atlas *a=&atlases[i];
        if(i==atlas_count){
            a->rgba=crash_calloc(SIDE*SIDE,4);
            texture_setup(&a->id);
            ++atlas_count;
        }
        unsigned xx=a->x, yy=a->y;
        if(xx+w>SIDE){ xx=0; yy+=a->row; }
        if(yy+h>SIDE) continue;
        if(yy!=a->y) a->row=0;
        a->x=xx+w; a->y=yy;
        if(h>a->row) a->row=h;
        *x=xx;*y=yy;
        return i;
    }
    crash_fail();
    return 0;
}
int TextureLoad(texinfo *t,fvec (*uv)[4]){
    if(t->uv_idx>=600 || t->color_mode>2) return -1;
    entry_ref ref={.eid=t->tpage};
    if(!ref.is_eid && !ref.en)return -1;
    eid_t eid=ref.is_eid?ref.eid:ref.en->eid;
    unsigned slot=0;
    while(slot<16 && texture_pages[slot].eid!=eid)++slot;
    if(slot==16 || !texture_pages[slot].page)return -1;
    if(generation!=(unsigned)cur_lid){clear_materials();generation=cur_lid;}
    const unsigned mode=t->color_mode,semi=t->semi_trans;
    unsigned w=4u<<(t->uv_idx%5),h=4u<<((t->uv_idx/5)%5);
    unsigned x=(t->segment*32+t->offs_x)*(8>>mode), y=t->offs_y*4;
    unsigned tag=t->offs_x | (t->offs_y<<5) | (t->segment<<10) | (mode<<12) |
        (semi<<14) | (t->clut_x<<16) | (t->clut_y<<20);
    unsigned k=(eid*2654435761u ^ tag*2246822519u ^ (w<<4) ^ h) & (MATERIALS-1);
    Material *m;
    for(unsigned probe=0;;++probe,k=(k+1)&(MATERIALS-1)){
        m=&materials[k];
        if(!m->w) {
            unsigned ax,ay,at=place(w,h,&ax,&ay);
            *m=(Material){eid,tag,ax,ay,at,w,h};
            Atlas *a=&atlases[at];
            const uint16_t *page=(const uint16_t*)texture_pages[slot].page;
            unsigned pitch=1024>>mode, clut=t->clut_x*16+t->clut_y*256;
            for(unsigned v=0;v<h;v++)for(unsigned u=0;u<w;u++){
                unsigned off=((y+v)&127)*pitch+((x+u)&(pitch-1));
                unsigned index=mode==0?(((const uint8_t*)page)[off/2]>>((off&1)*4))&15:
                               mode==1?((const uint8_t*)page)[off]:0;
                uint16_t raw=mode==2?page[off]:page[(clut+index)&32767];
                a->rgba[(ay+v)*SIDE+ax+u]=pixel_5551_8888(raw,semi);
            }
            a->dirty=1; break;
        }
        if(m->eid==eid && m->tag==tag && m->w==w && m->h==h)break;
        if(probe+1==MATERIALS)crash_fail();
    }
    for(int i=0;i<4;i++){
        (*uv)[i].x=(m->x+uv_map[t->uv_idx][i].x+0.5f)/SIDE;
        (*uv)[i].y=(m->y+uv_map[t->uv_idx][i].y+0.5f)/SIDE;
    }
    return m->at;
}
static void triangle(const vec *v,const rgba *c,const fvec *uv,int at,unsigned flags,int a,int b,int d){
    if(used+3>VERTICES)crash_fail();
    unsigned mode=flags&3;
    if(!run_count || runs[run_count-1].atlas!=at || runs[run_count-1].mode!=mode)
        runs[run_count++]=(Run){at,mode,used,0};
    runs[run_count-1].count+=3;
    const int ix[]={a,b,d};
    for(int i=0;i<3;i++){
        int j=ix[i];
        vertices[used++]=(Vertex){120.0f-v[j].y,216.0f+v[j].x*0.625f,at<0?0:uv[j].x,at<0?0:uv[j].y,
            {c[j].r>>24,c[j].g>>24,c[j].b>>24,255}};
    }
}
static void pointers(void){
    glVertexPointer(2,GL_FLOAT,sizeof(Vertex),0);
    glTexCoordPointer(2,GL_FLOAT,sizeof(Vertex),(void*)offsetof(Vertex,u));
    glColorPointer(4,GL_UNSIGNED_BYTE,sizeof(Vertex),(void*)offsetof(Vertex,col));
}
void gpu_scene(void *head,unsigned rgb,const uint16_t *background){
    if(!vertices){
        vertices=crash_malloc(VERTICES*sizeof(Vertex));
        runs=crash_malloc(VERTICES/3*sizeof(Run));
        glGenBuffers(1,&vbo);
    }
    used=run_count=0; sky=rgb; has_bg=background!=NULL;
    if(background){
        static uint16_t image[128][256];
        memcpy(image,background,120*256*2);
        if(!back_texture)texture_setup(&back_texture);
        glBindTexture(GL_TEXTURE_2D,back_texture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,256,128,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,image);
        const float xy[][4]={{240,56,0,0},{0,56,0,120.f/128},{240,376,1,0},{0,376,1,120.f/128}};
        for(int i=0;i<4;i++)vertices[used++]=(Vertex){xy[i][0],xy[i][1],xy[i][2],xy[i][3],{255,255,255,255}};
    }
    for(prim_struct *p=head;p;p=PRIM_NEXT(p)){
        if(p->type==1){
            poly3i *q=(void*)p;
            triangle(q->verts,q->colors,q->uvs,q->texid,q->flags,0,1,2);
        } else if(p->type>=2){
            poly4i *q=(void*)p; int at=p->type==3?-1:q->texid;
            triangle(q->verts,q->colors,q->uvs,at,q->flags,0,1,3);
            triangle(q->verts,q->colors,q->uvs,at,q->flags,3,2,0);
        }
    }
    for(unsigned i=0;i<atlas_count;i++)if(atlases[i].dirty){
        glBindTexture(GL_TEXTURE_2D,atlases[i].id);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,SIDE,SIDE,0,GL_RGBA,GL_UNSIGNED_BYTE,atlases[i].rgba);
        atlases[i].dirty=0;++gpu_uploads;
    }
    glBindBuffer(GL_ARRAY_BUFFER,vbo);
    glBufferData(GL_ARRAY_BUFFER,used*sizeof(Vertex),vertices,GL_DYNAMIC_DRAW);
    gpu_triangles+=(used-4*has_bg)/3;gpu_batches+=run_count;++gpu_frames;
}
void gpu_draw(void){
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);glScissor(0,56,240,320);
    glClearColor(((sky>>16)&255)/255.f,((sky>>8)&255)/255.f,(sky&255)/255.f,1);
    glClear(GL_COLOR_BUFFER_BIT);
    if(vbo){
        glBindBuffer(GL_ARRAY_BUFFER,vbo);pointers();
        glEnableClientState(GL_COLOR_ARRAY);glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_MODULATE);
        glDisable(GL_BLEND);
        if(has_bg){glEnable(GL_TEXTURE_2D);glBindTexture(GL_TEXTURE_2D,back_texture);glDrawArrays(GL_TRIANGLE_STRIP,0,4);}
        /* C1 textures use 128 as neutral vertex light. ES 1.1's texture
           combiner doubles the modulated RGB while preserving texture alpha. */
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, 0x8570); /* GL_COMBINE */
        glTexEnvi(GL_TEXTURE_ENV, 0x8571, GL_MODULATE); /* GL_COMBINE_RGB */
        glTexEnvi(GL_TEXTURE_ENV, 0x8572, GL_MODULATE); /* GL_COMBINE_ALPHA */
        glTexEnvi(GL_TEXTURE_ENV, 0x8573, 2); /* GL_RGB_SCALE */
        glEnable(GL_BLEND);
        for(unsigned i=0;i<run_count;i++){
            Run r=runs[i];
            if(r.atlas<0)glDisable(GL_TEXTURE_2D);
            else{glEnable(GL_TEXTURE_2D);glBindTexture(GL_TEXTURE_2D,atlases[r.atlas].id);}
            glBlendFunc(r.mode==1||r.mode==2?GL_ONE:GL_SRC_ALPHA,
                        r.mode==1?GL_ONE:r.mode==2?GL_ONE_MINUS_SRC_COLOR:GL_ONE_MINUS_SRC_ALPHA);
            glDrawArrays(GL_TRIANGLES,r.start,r.count);
        }
    }
    glDisable(GL_SCISSOR_TEST);
}
