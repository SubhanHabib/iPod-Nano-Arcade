#include "hb_gl_surface.h"
#include "hb_surface_input.h"
#include "hb_shared.h"
#include "hb_sdk.h"
#include "../core.h"
#include "../../nano-touch.h"
#include "../../nano-controls.h"
#include "../arcade/video-gl.h"
#include <string.h>
#define NANO_PS1_DISC 1
#define NANO_FIXED_LANDSCAPE 1
extern const uint8_t *hb_font8x8_glyph(char);
extern int nano_begin(void), nano_step(unsigned), nano_close(void);
extern unsigned crash_error;
extern void gpu_draw(void);
static const bool wide=true;
const bool ps1_demo=false;
static const int w=432,h=240,nw=240,gh=240;
static const uint32_t white=0xfffaf8e9,aqua=0xff66e7d2;
static bool started;
// Also observed by the simulator to distinguish a running game from its error screen.
static volatile bool running;
static unsigned next_tick, painted=~0u;
static void dot(int x,int y,uint32_t color){arcade_gl.dot(239-y,x,color);}
static void label(int cx, int cy, const char *s, uint32_t color) {
    int x = cx - 4*(int)strlen(s);
    for (; *s; ++s,x+=8) {
        const uint8_t *g=hb_font8x8_glyph(*s);
        for (int y=0; y<8; ++y)
            for (int i=0; i<8; ++i)
                if (g[y] & (128u>>i)) dot(x+i,cy-4+y,color);
    }
}
#include "../controller.inc"

static unsigned native_pad(unsigned keys) {
    static const struct { unsigned ui, c1; } map[] = {
        {UP,0x1000},{RIGHT,0x2000},{DOWN,0x4000},{LEFT,0x8000},
        {PS_TRIANGLE,0x10},{PS_CIRCLE,0x20},{PS_CROSS,0x40},{PS_SQUARE,0x80},
        {PS_L2,1},{PS_R2,2},{PS_L1,4},{PS_R1,8},{SELECT,0x100},{START,0x800}
    };
    unsigned pad = 0;
    for (unsigned i=0; i<sizeof(map)/sizeof(map[0]); ++i)
        if (keys & map[i].ui) pad |= map[i].c1;
    return pad;
}

void gl_app_init(void) { hb_shared->prepare_unload=nano_close; }
void gl_app_frame(int width,int height,uint32_t frame) {
    (void)frame;
    arcade_gl_frame(width,height);
    if(!started){
        started=true;
        arcade_gl.clear(0);
        arrange_controls();
        running=nano_begin();
    }
    hb_spoint_t touch;
    hb_surface_touch_read(&touch);
    unsigned keys=touch.down?input(touch.x,touch.y):0;
    const hb_touch_snap_t *s=&hb_shared->touch_snap;
    if(s->magic==HB_TOUCH_SNAP_MAGIC)
        for(unsigned i=1;i<HB_MAX_FINGERS;i++)
            if(s->finger[i][1]==0 || s->finger[i][1]==2) keys|=input(s->finger[i][2],s->finger[i][3]);
    uint32_t now=hb_time_uptime_us();
    if(running && (!next_tick || (int32_t)(now-next_tick)>=0)){
        if(!next_tick || now-next_tick>=40000)next_tick=now;
        next_tick+=40000;
        running=nano_step(native_pad(keys));
    }
    if(keys!=painted){overlay(keys);painted=keys;}
    if(!running)label(216,112,crash_error==2?"Out of game memory":"Game data or engine error",white);
    gpu_draw();
    arcade_gl_frame(width,height);
    arcade_gl_controls();
}
