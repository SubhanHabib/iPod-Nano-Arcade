#include "module.h"
#include "video-gl.h"
#include "../fps-hud.h"
#include "hb_gl_surface.h"
#include "cores.h"
#include "menu_art.h"
#ifdef VBA_HASH
#include "goodboy.h"
static int test_phase;
static char test_result[40];
#endif
#include "hb_heap.h"
#include "hb_reloc.h"
#include "hb_sdk.h"

#ifdef NANO_BEACH_TEST
#define BUNDLE "/Apps/Beach Test.nanoapp/"
#else
#define BUNDLE "/Apps/Arcade.nanoapp/"
#endif
static const struct {
    const char *title, *path, *graphics_log;
    uint32_t hash;
    bool rgba_tiles;
} systems[] = {
    {"Genesis / Mega Drive", BUNDLE "genesis.hbapp", "/Data/Genesis/graphics.txt", GENESIS_HASH, true},
    {"Game Boy / Color", BUNDLE "pocket.hbapp", "/Data/Pocket/graphics.txt", POCKET_HASH, true},
    {"Game Boy Advance", BUNDLE "advance.hbapp", "/Data/Advance/graphics.txt", ADVANCE_HASH, true},
    {"PlayStation", BUNDLE "ps1.hbapp", "/Data/PS1/graphics.txt", PS1_HASH, true},
    {"Genesis (PicoDrive)", BUNDLE "picodrive.hbapp", "/Data/Genesis/graphics.txt", PICODRIVE_HASH, true},
};
enum { COUNT = sizeof(systems) / sizeof(systems[0]), FIRST_ROW = 58, ROW_HEIGHT = 64 };
static int panel_w,panel_h;
static void *arena;
static arcade_frame_t game_frame;
static int (*game_unload)(void);
static int pressed;
static bool settings, show_counter;
static bool wait_for_lift, returning;

static void label(int x, int y, const char *s, int scale, uint32_t color) {
    for (; *s; ++s, x += 8 * scale) {
        const uint8_t *bitmap = hb_font8x8_glyph(*s);
        for (int j = 0; j < 8; ++j)
            for (int i = 0; i < 8; ++i)
                if (bitmap[j] & (0x80u >> i))
                    for (int a=0;a<scale;++a) for (int b=0;b<scale;++b)
                        arcade_gl.dot(x+i*scale+a,y+j*scale+b,color|0xff000000u);
    }
}

static void fill(int x0,int y0,int x1,int y1,uint32_t c) {
    for (int y=y0;y<y1;++y) for (int x=x0;x<x1;++x) arcade_gl.dot(x,y,c|0xff000000u);
}
static int text_w(const char *s,int scale){int n=0;while(s[n])++n;return n*8*scale;}
/* iPod-style list: light nav bar, white rows, blue highlight. */
/* Draw a 2-bit coverage bitmap. Two blend shades keep within the 16-color UI palette. */
static void art(const art_t *a,int x,int y,uint32_t full,uint32_t mid,uint32_t light) {
    for (int j=0;j<a->h;++j) for (int i=0;i<a->w;++i) {
        int k=j*a->w+i, v=(a->px[k>>2]>>((k&3)*2))&3;
        if (v) arcade_gl.dot(x+i,y+j,(v==3?full:v==2?mid:light)|0xff000000u);
    }
}
static const art_t *const system_text[]={&t_genesis,&t_gameboy,&t_advance,&t_playstation,&t_picodrive};
static const art_t *const system_icon[]={&i_genesis,&i_gameboy,&i_advance,&i_playstation,&i_genesis};
static void nav_bar(const art_t *title,bool settings_link) {
    int w=panel_w;
    fill(0,0,w,54,0xf7f7f7);
    fill(0,54,w,55,0xb0b0b0);
    art(title,settings_link?16:(w-title->w)/2,(54-title->h)/2,0x000000,0x5c5c5c,0xb0b0b0);
    if (settings_link) art(&t_settings,w-t_settings.w-12,(54-t_settings.h)/2,0x007aff,0x007aff,0xb0b0b0);
}
static void chevron(int x,int y,uint32_t c) {
    for (int k=0;k<6;++k){ fill(x+k,y+k,x+k+2,y+k+2,c); fill(x+k,y+11-k,x+k+2,y+13-k,c); }
}
static void row(int i,const art_t *icon,const art_t *text,const art_t *value,bool hot) {
    int w=panel_w, y=FIRST_ROW+i*ROW_HEIGHT;
    fill(0,y,w,y+ROW_HEIGHT,hot?0x2f7bf5:0xffffff);
    uint32_t a=hot?0xffffff:0x000000, m=hot?0xffffff:0x5c5c5c, l=hot?0x2f7bf5:0xb0b0b0;
    int tx=18;
    if (icon) { art(icon,10,y+(ROW_HEIGHT-icon->h)/2,hot?0xffffff:0x3a3a3c,hot?0xffffff:0x5c5c5c,l); tx=58; }
    art(text,tx,y+(ROW_HEIGHT-text->h)/2,a,m,l);
    if (value) art(value,w-value->w-18,y+(ROW_HEIGHT-value->h)/2,hot?0xffffff:0x8e8e93,hot?0xffffff:0xb0b0b0,l);
    else chevron(w-17,y+ROW_HEIGHT/2-6,hot?0xffffff:0xc7c7cc);
    if (!hot) fill(tx,y+ROW_HEIGHT-1,w,y+ROW_HEIGHT,0xd9d9de);
}
static void picker(const char *message) {
    int w=panel_w;
    arcade_gl_menu();
    fill(0,0,w,panel_h,0xffffff);
    if (settings) {
        nav_bar(&t_settings_title,false);
        row(0,0,&t_showfps,show_counter?&t_on:&t_off,false);
        row(1,0,&t_back,0,false);
        if (message) label(12,FIRST_ROW+2*ROW_HEIGHT+16,message,1,0xff3b30);
        return;
    }
    nav_bar(&t_arcade,true);
    for (int i = 0; i < COUNT; ++i) row(i,system_icon[i],system_text[i],0,i==pressed);
#ifdef VBA_HASH
    art(&t_goodboy,16,FIRST_ROW+COUNT*ROW_HEIGHT+20,0x007aff,0x007aff,0xb0b0b0);
    if (message) label(10, FIRST_ROW + COUNT * ROW_HEIGHT + 44, message, 1, 0x000000);
#else
    if (message) label(10, FIRST_ROW + COUNT * ROW_HEIGHT + 16, message, 1, 0x3a3a3c);
#endif
    (void)w;
}

/* The resident calls this even on Home. Keep its hook in the launcher while
   idle between frames, since a core may install its own hook after a ROM opens. */
static int unload(void) {
    hb_shared->prepare_unload = game_unload;
    int ready = !game_unload || game_unload();
    game_unload = hb_shared->prepare_unload;
    if (!ready) {
        hb_shared->prepare_unload = unload;
        return 0;
    }
    hb_shared->prepare_unload = 0;
    game_unload = 0;
    game_frame = 0;
    if (HB_APP_AUX_BLOCK) {
        hb_os_free(HB_APP_AUX_BLOCK);
        HB_APP_AUX_BLOCK = 0;
    }
    if (arena) hb_os_free(arena);
    arena = 0;
    return 1;
}

static void open_system(int index) {
    uint32_t length;
    const char *path = systems[index].path;
    uint32_t hash = systems[index].hash;
    const arcade_video_t *video = &arcade_gl;
#ifdef VBA_HASH
    if (test_phase) {
        goodboy_begin(test_phase - 1);
        video = &goodboy_video;
        if (test_phase == 2) { path = BUNDLE "vba.hbapp"; hash = VBA_HASH; }
    }
#endif
    arcade_entry_t entry = (arcade_entry_t)hb_reloc_load_file_verified(
        path, &arena, &length, hash);
    if (!entry) {
#ifdef VBA_HASH
        test_phase = 0;
#endif
        uint32_t reason = hb_reloc_file_status() >> 24;
        const char *message = reason == 3 ? "Too little free RAM" :
                              reason == 1 ? "Core file missing" : "Could not load core file";
#ifdef NANO_BEACH_TEST
        uint32_t length = 0;
        while (message[length]) ++length;
        hb_fs_write("/Data/Crash/pcsx-launch.txt", message, length);
#endif
        picker(message);
        return;
    }
    arcade_gl_select(systems[index].graphics_log, systems[index].rgba_tiles, systems[index].title);
    game_frame = entry(0,panel_w,panel_h,hb_shared,video);
    game_unload = hb_shared->prepare_unload;
    hb_shared->prepare_unload = unload;
    if (!game_frame) {
#ifdef VBA_HASH
        test_phase = 0;
#endif
        unload();
        picker("Core could not start");
    }
}

void gl_app_init(void) {
#ifdef NANO_BEACH_TEST
    static const char start[] = "Beach Test opened";
    hb_fs_write("/Data/Crash/pcsx-launch.txt", start, sizeof(start) - 1);
#endif
    pressed = -1;
    show_counter=fps_enabled(); arcade_gl_show_fps(show_counter);
    wait_for_lift = true;
}

static void dispatch(const hb_spoint_t *touch) {
    if (game_frame) {
        if (!returning) {
            hb_shared->prepare_unload = game_unload;
            returning = !game_frame(touch);
            game_unload = hb_shared->prepare_unload;
            hb_shared->prepare_unload = unload;
        }
        if (returning && unload()) {
            returning = false;
            wait_for_lift = true;
            picker(0);
        }
        return;
    }
    if (wait_for_lift) {
        wait_for_lift = touch->down;
        return;
    }
    if (settings) {
        if (touch->down) {
            bool failed=false;
            if (touch->y>=FIRST_ROW && touch->y<FIRST_ROW+ROW_HEIGHT) {
                if (fps_set(!show_counter)) { show_counter=!show_counter; arcade_gl_show_fps(show_counter); }
                else failed=true;
            } else if (touch->y>=FIRST_ROW+ROW_HEIGHT && touch->y<FIRST_ROW+2*ROW_HEIGHT) settings=false;
            wait_for_lift=true;
            picker(failed?"Could not save setting":0);
        }
        return;
    }
    if (touch->down) {
        if (touch->x>=panel_w-94 && touch->y<55) {
            settings=true; pressed=-1; wait_for_lift=true; picker(0); return;
        }
        int index = -1;
        if (touch->x >= 0 && touch->x < panel_w && touch->y >= FIRST_ROW &&
            touch->y < FIRST_ROW + ROW_HEIGHT * COUNT)
            index = (touch->y - FIRST_ROW) / ROW_HEIGHT;
#ifdef VBA_HASH
        if (touch->x >= 0 && touch->x < panel_w && touch->y >= FIRST_ROW + COUNT * ROW_HEIGHT && touch->y < FIRST_ROW + COUNT * ROW_HEIGHT + 47) index = COUNT;
#endif
        if (pressed != index) {
            pressed = index;
            picker(0);
        }
    } else if (pressed >= 0) {
        int index = pressed;
        pressed = -1;
#ifdef VBA_HASH
        if (index == COUNT) { test_phase = 2; open_system(2); return; }
#endif
        open_system(index);
    }
}

void gl_app_frame(int w,int h,uint32_t frame) {
    (void)frame;
    if (w<200 || w>240 || h<350 || h>432) return;
    bool first=panel_w==0;
    panel_w=w; panel_h=h;
    arcade_gl_frame(w,h);
#ifdef NANO_BEACH_TEST
    if (first) open_system(3); /* PlayStation */
#else
    if (first) picker(0);
#endif
    hb_spoint_t touch;
    hb_surface_touch_read(&touch);
    uint32_t start = (uint32_t)hb_time_uptime_us();
    dispatch(&touch);
    uint32_t core_end = (uint32_t)hb_time_uptime_us();
    arcade_gl_present();
    arcade_gl_timing(start, core_end, (uint32_t)hb_time_uptime_us(), game_frame != 0);
#ifdef VBA_HASH
    if (test_phase && game_frame && goodboy_after_present()) {
        if (!unload()) return;
        // Save each completed core before loading the next. A reset in the
        // recompiler must not discard a measured baseline or interpreter run.
        if (!goodboy_save(test_result, sizeof(test_result))) {
            test_phase = 0;
            picker("Could not save test log");
        } else if (test_phase == 1) {
            test_phase = 0;
            wait_for_lift = true;
            picker(test_result);
        } else {
            test_phase = test_phase == 2 ? 3 : 1;
            open_system(2);
        }
    }
#endif
}
