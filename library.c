#include "library.h"
#include "video.h"
#include "hb_sdk.h"
#include <string.h>
/* Each title is a single ASCII display name in library.txt. The preparer stores
   its file under Games/<slot>/ so display names never become path components. */
enum { MAX_GAMES = 32, TITLE = 76, PAGE = 5 };
static char manifest[MAX_GAMES * (TITLE + 1) + 1];
static char *titles[MAX_GAMES];
static char path[96], folder[64];
static const char *system_name;
static unsigned entries, page;
static bool waiting, pressed;
static bool show_back, back_requested;
extern const uint8_t *hb_font8x8_glyph(char);
static void text(int x,int y,const char *s,unsigned limit,uint32_t ink) {
    int w=hb_raw_w();
    uint32_t *pixels=hb_raw_fb();
    while (*s && limit-- && x+8<=w) {
        const uint8_t *glyph=hb_font8x8_glyph(*s++);
        for (int j=0;j<8;j++) for(int i=0;i<8;i++)
            if(glyph[j] & (128>>i)) {
                if (nano_video) nano_video->dot(x+i,y+j,ink);
                else pixels[(y+j)*w+x+i]=ink;
            }
        x+=8;
    }
}
static void draw(void) {
    const uint32_t bright=0xfff4f5f1, accent=0xff79dfd0;
    int w=hb_raw_w();
    if (nano_video) nano_video->clear(0);
    else hb_raw_fill(0xff000000);
    text(12,16,system_name,24,accent);
    if(show_back) text(w-84,16,"< Systems",9,accent);
    unsigned chars=(w-24)/8;
    for(unsigned i=0;i<PAGE && page*PAGE+i<entries;i++) {
        int y=48+i*48;
        const char *s=titles[page*PAGE+i];
        if (nano_video) {
            for (int yy=y-6;yy<y+36;++yy) for (int xx=6;xx<w-6;++xx) nano_video->dot(xx,yy,0xff242424);
        } else hb_raw_fill_rect(6,y-6,w-12,42,0xff242424);
        text(12,y+3,s,chars,bright);
        if(strlen(s)>chars) text(12,y+17,s+chars,chars,bright);
    }
    if(page) text(12,312,"< Previous",10,accent);
    if((page+1)*PAGE<entries) text(w-68,312,"Next >",6,accent);
}
static void append(char *dst,const char *a,const char *b) {
    size_t n=strlen(a);
    memcpy(dst,a,n);
    memcpy(dst+n,b,strlen(b)+1);
}
bool nano_library_open(const char *system) {
    system_name=system; entries=page=0; waiting=pressed=false;
#ifdef NANO_BEACH_TEST
    entries = 1;
    strcpy(folder, "/Data/PS1/Games/00/");
    return false;
#endif
    append(folder,"/Data/",system);
    append(path,folder,"/library.txt");
    uint32_t n=hb_fs_size(path);
    if(!n || n>=sizeof(manifest) || hb_fs_read(path,manifest,n)!=n) return false;
    manifest[n]=0;
    char *s=manifest;
    while(*s && entries<MAX_GAMES) {
        char *begin=s;
        while(*s && *s!='\n') ++s;
        if(s==begin || s-begin>TITLE) { entries=0; return false; }
        if(*s) *s++=0;
        titles[entries++]=begin;
    }
    if(*s || !entries) { entries=0; return false; }
    waiting=true; draw(); return true;
}
bool nano_library_waiting(void) { return waiting; }
void nano_library_enable_back(void) {
    show_back=true;
    if(waiting) draw();
}
bool nano_library_back_requested(void) { return back_requested; }
bool nano_library_touch(const hb_spoint_t *t) {
    if(!t->down) { pressed=false; return false; }
    if(pressed) return false;
    pressed=true;
    if(show_back && t->y>=0 && t->y<42 && t->x>=hb_raw_w()-100) {
        back_requested=true; return false;
    }
    if(t->y>=292 && t->y<345) {
        if(t->x<hb_raw_w()/2 && page) --page;
        else if(t->x>=hb_raw_w()/2 && (page+1)*PAGE<entries) ++page;
        draw(); return false;
    }
    if(t->y<42 || t->y>=42+48*PAGE) return false;
    unsigned slot=page*PAGE+(t->y-42)/48;
    if(slot>=entries) return false;
    char suffix[]="/Games/00/";
    suffix[7]+=(char)(slot/10);
    suffix[8]+=(char)(slot%10);
    memcpy(folder+strlen(folder),suffix,sizeof(suffix));
    waiting=false; return true;
}
const char *nano_library_cart(const char *fallback) {
    if(!entries || waiting) return fallback;
    append(path,folder,"cart.bin"); return path;
}
const char *nano_library_disc(const char *file) {
    append(path,entries && !waiting ? folder : "/Data/PS1/",file);
    return path;
}
