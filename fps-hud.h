#pragma once
#include "hb_sdk.h"
#include <stdbool.h>
#include <stdint.h>

#define FPS_PREF "/Data/NanoArcade/show-fps"
typedef struct { uint32_t since, changes; unsigned value; bool started; } fps_meter_t;

static inline bool fps_enabled(void) {
    char flag;
    return hb_fs_read(FPS_PREF,&flag,1)==1 && flag=='1';
}
static inline bool fps_set(bool on) {
    hb_fs_mkdir("/Data/NanoArcade");
    char flag=on?'1':'0';
    return hb_fs_write(FPS_PREF,&flag,1);
}
static inline void fps_tick(fps_meter_t *m,uint32_t now) {
    if (!m->started) { m->started=true; m->since=now; }
    uint32_t elapsed=now-m->since;
    if (elapsed>=1000000u) {
        m->value=(unsigned)(((uint64_t)m->changes*1000000u+elapsed/2)/elapsed);
        m->changes=0; m->since=now;
    }
}
// Only two digits and a dark backing. The caller chooses a clear corner.
static inline void fps_number(unsigned value,int x,int y,void (*pixel)(int,int,uint32_t)) {
    char digits[2]={(char)('0'+(value>99?9:value/10)),(char)('0'+(value>99?9:value%10))};
    for (int k=0;k<2;++k) {
        const uint8_t *g=hb_font8x8_glyph(digits[k]);
        for(int row=-1;row<9;++row) for(int col=0;col<8;++col) {
            bool lit=(k||value>=10) && row>=0 && row<8 && (g[row]&(128u>>col));
            pixel(x+k*8+col,y+row,lit?0xffffffffu:0xff141414u);
        }
    }
}
