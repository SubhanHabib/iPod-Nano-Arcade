// Replay each cartridge through the installed Arcade Pocket module and its GL display.
#include "../arcade/video-gl.h"
#include "../module.h"
#include "cores.h"
#include "hb_gl_surface.h"
#include "hb_heap.h"
#include "hb_reloc.h"
#include "hb_sdk.h"
#include <string.h>

enum { POCKET_GAMES = 8, ALL_GAMES = 17, MAX_FRAMES = 8192, PIXELS = 320 * 240 };
static struct {
    uint32_t slot, warmup, count, rom_hash, expected[3], version;
    uint8_t keys[MAX_FRAMES];
} plan;
static struct {
    uint32_t status, rom_hash, frames, changed, us, checks[3];
} result;
static uint16_t previous[PIXELS];
static arcade_video_t measured;
static arcade_frame_t play;
static int (*game_unload)(void);
static void *arena;
static unsigned char order[ALL_GAMES];
static unsigned order_index, order_count;
static bool explicit_order;
static unsigned games, end_title, logic_steps, sample_start, picture_width, picture_height;
static unsigned title, frame, selection, start, last_progress, failures;
static bool submitted, finished, started;
static bool capture_all;
static uint32_t last_activity;
static unsigned progress_step;

// Same idle activity as the Nano SDK's LVGL wake lock. This GL app uses
// its existing frame callback as the timer, so closing it releases the lock.
__attribute__((noinline,used)) void nano_benchmark_activity(void) {
    typedef void *(*get_model_t)(void);
    typedef void (*send_event_t)(void *, int);
    void *model = ((get_model_t)0x0842ae81u)();
    if (model) ((send_event_t)0x084069d9u)(model, 4);
}
static void keep_active(uint32_t now) {
    if (!last_activity || now - last_activity >= 10000000u) {
        nano_benchmark_activity();
        last_activity = now;
    }
    // Keep progress writes out of the timed window.
    if (!sample_start && logic_steps >= progress_step) {
        uint32_t position[] = {title, logic_steps, now};
        hb_fs_write("/Data/Pocket/Tests/warmup.bin", position, sizeof(position));
        progress_step = logic_steps + 256;
    }
}
/* Capture the compositor on the callback following presentation, outside the
   timed interval. The rotation uses the ordinary on-screen button. */
static enum { NO_CAPTURE, LANDSCAPE_READY, ROTATING, PORTRAIT_READY } capture;
static bool sonic_run, sonic_started, sonic_wide, sonic_turn_sent, sonic_landscape_saved;
static unsigned sonic_start;
static char plan_path[]="/Data/Pocket/Tests/0.bin";
static char result_path[]="/Data/Pocket/Tests/0.fps";
extern const uint8_t *hb_font8x8_glyph(char);
static void message(const char *s) {
    arcade_gl_menu();
    arcade_gl.clear(0);
    for (int x=8; *s; ++s,x+=8) {
        const uint8_t *glyph=hb_font8x8_glyph(*s);
        for (int y=0;y<8;++y) for(int i=0;i<8;++i)
            if(glyph[y] & (128u>>i)) arcade_gl.dot(x+i,119+y,0xffffffff);
    }
}
static int unload(void) {
    hb_shared->prepare_unload=game_unload;
    if(game_unload && !game_unload()) { hb_shared->prepare_unload=unload; return 0; }
    game_unload=NULL;
    if(HB_APP_AUX_BLOCK) { hb_os_free(HB_APP_AUX_BLOCK); HB_APP_AUX_BLOCK=NULL; }
    if(arena) hb_os_free(arena);
    arena=NULL; play=NULL; hb_shared->prepare_unload=NULL;
    return 1;
}
static const char slot_ids[]="0123456789ABCDEFG";
static unsigned buttons(void) {
    unsigned step=logic_steps++;
    unsigned length=plan.warmup+plan.count;
    return capture == NO_CAPTURE ? plan.keys[step<length ? step : length-1] : 0;
}
static void present(const uint16_t *src,int w,int h,int stride,int left,int dw,int dh,bool landscape) {
    arcade_gl.game(src,w,h,stride,left,dw,dh,landscape);
    if(w<=0 || h<=0 || w>320 || h>240 || stride<w) return;
    if (capture != NO_CAPTURE) {
        if (capture == ROTATING && !landscape) capture = PORTRAIT_READY;
        return;
    }
    ++frame;
    submitted=true;
    if (!sample_start && logic_steps>=plan.warmup) sample_start=frame;
    if (!sample_start) return;
    unsigned i=frame-sample_start;
    bool changed=picture_width!=(unsigned)w || picture_height!=(unsigned)h;
    for (int y=0;y<h;++y) {
        uint16_t *dst=previous+y*w;
        const uint16_t *row=src+y*stride;
        if (!changed && memcmp(dst,row,w*sizeof(*dst))) changed=true;
        memcpy(dst,row,w*sizeof(*dst));
    }
    picture_width=w;
    picture_height=h;
    if(i && changed) ++result.changed;
    if(i==0 || i==plan.count/2 || i==plan.count) {
        unsigned hash=2166136261u;
        const uint8_t *p=(const uint8_t *)previous;
        for(unsigned j=0;j<w*h*sizeof(*previous);++j) hash=(hash^p[j])*16777619u;
        result.checks[i==0?0:i==plan.count?2:1]=hash;
    }
}
static bool open_core(const char *path, uint32_t hash) {
    uint32_t length;
    arcade_entry_t entry=(arcade_entry_t)hb_reloc_load_file_verified(path,&arena,&length,hash);
    if (!entry) return false;
    play=entry(NULL,240,432,hb_shared,&measured);
    game_unload=hb_shared->prepare_unload;
    hb_shared->prepare_unload=unload;
    return play!=NULL;
}
static bool open_title(void) {
    memset(&result,0,sizeof(result));
    plan_path[19]=slot_ids[title];
    result_path[19]=slot_ids[title];
    unsigned size=hb_fs_size(plan_path);
    if(size<32 || size>sizeof(plan) || hb_fs_read(plan_path,&plan,size)!=size ||
       plan.version!=(title<8 ? 1u : title<14 ? 2u : 3u) || plan.slot>=32 || !plan.warmup || plan.count<2 ||
       plan.warmup>MAX_FRAMES || plan.count>MAX_FRAMES-plan.warmup ||
       size!=32+plan.warmup+plan.count) return false;
    result.rom_hash=plan.rom_hash;
    if (games==ALL_GAMES)
        hb_fs_write("/Data/Pocket/Tests/current.txt",slot_ids+title,1);
    progress_step=0;
    frame=selection=logic_steps=sample_start=picture_width=picture_height=0; submitted=false;
    measured=arcade_gl; measured.benchmark_pad=buttons; measured.game=present;
    arcade_gl_select("/Data/Pocket/Tests/graphics.txt",true);
    last_progress=hb_time_uptime_us();
    if (plan.version>1) measured.test_mode=ARCADE_TEST_LIBRARY;
    if (plan.version==2) return open_core("/Apps/Arcade.nanoapp/advance.hbapp",ADVANCE_HASH);
    if (plan.version==3) return open_core("/Apps/Arcade.nanoapp/genesis.hbapp",GENESIS_HASH);
    return open_core("/Apps/Arcade.nanoapp/pocket.hbapp",POCKET_HASH);
}
/* Trigger only on a test installation that has verified the Sonic 1 cartridge
   in slot zero. Clock the button sequence from the first rendered game frame. */
static void sonic_picture(const uint16_t *src,int w,int h,int stride,int left,int dw,int dh,bool wide) {
    arcade_gl.game(src,w,h,stride,left,dw,dh,wide);
    if (!sonic_started) { sonic_started=true; sonic_start=hb_time_uptime_us(); }
    sonic_wide=wide;
}
static void sonic_step(void) {
    unsigned elapsed=hb_time_uptime_us()-sonic_start;
    if (!play) {
        measured=arcade_gl;
        measured.game=sonic_picture;
        arcade_gl_select("/Data/Pocket/Tests/sonic-graphics.txt",true);
        sonic_start=hb_time_uptime_us();
        if (!open_core("/Apps/Arcade.nanoapp/genesis.hbapp",GENESIS_HASH)) goto failed;
        elapsed=0;
    }
    hb_spoint_t t={0};
    if (!selection++) { t.down=true; t.x=110; t.y=54; }
    else if (sonic_started && elapsed>=10300000u && elapsed<10500000u) {
        t.down=true; t.x=181; t.y=216; /* Start, below the artwork */
    } else if (sonic_started && elapsed>=15000000u && elapsed<17800000u) {
        t.down=true; t.x=48; t.y=78; /* Right */
    } else if (sonic_started && elapsed>=17800000u && !sonic_turn_sent) {
        sonic_landscape_saved=hb_screenshot_take();
        t.down=true; t.x=119; t.y=20;
        sonic_turn_sent=true;
    } else if (sonic_turn_sent && !sonic_wide) {
        bool portrait_saved=hb_screenshot_take();
        if (!sonic_landscape_saved || !portrait_saved) goto failed;
        goto done;
    }
    if (elapsed>25000000u) goto failed;
    hb_shared->prepare_unload=game_unload;
    play(&t);
    game_unload=hb_shared->prepare_unload;
    hb_shared->prepare_unload=unload;
    arcade_gl_present();
    return;
failed:
    ++failures;
done:
    if (!unload()) { finished=true; message("Close Pocket Test and retry"); }
    arcade_gl_menu();
    sonic_run=false;
}
static void complete(unsigned status) {
    result.status=status;
    if(!unload()) {finished=true;message("Close Pocket Test and retry");return;}
    if(!hb_fs_write(result_path,&result,sizeof(result))) {
        finished=true;message("Could not write test result");return;
    }
    if(status!=1) ++failures;
    if (++order_index < order_count) {
        title=order[order_index];
    } else {
        title=end_title;
        if (explicit_order) hb_fs_remove("/Data/Pocket/Tests/run-once");
        finished=true;
        message(failures ? "Done - see saved results" : "Done - all results saved");
    }
}
void gl_app_init(void) {}
void gl_app_frame(int w,int h,uint32_t tick) {
    (void)tick;
    arcade_gl_frame(w,h);
    bool turn = capture == LANDSCAPE_READY;
    if (turn || capture == PORTRAIT_READY) {
        hb_screenshot_take();
        if (turn) capture = ROTATING;
        else {
            capture = NO_CAPTURE;
            complete(result.status);
        }
    }
    if(!started) {
        started=true;
        sonic_run=hb_fs_exists("/Data/Pocket/Tests/sonic-capture");
        // A fresh run cannot inherit successful results from an interrupted older run.
        games=hb_fs_exists("/Data/Pocket/Tests/full-suite") ? ALL_GAMES : POCKET_GAMES;
        capture_all=hb_fs_exists("/Data/Pocket/Tests/press-shots");
        char resume;
        if (games==ALL_GAMES && hb_fs_read("/Data/Pocket/Tests/resume-at",&resume,1)==1) {
            const char *next=strchr(slot_ids,resume);
            if (resume && next) { title=(unsigned)(next-slot_ids); sonic_run=false; }
        }
        end_title=games;
        char stop;
        if (hb_fs_read("/Data/Pocket/Tests/stop-after",&stop,1)==1 && stop) {
            const char *last=strchr(slot_ids,stop);
            if (last && (unsigned)(last-slot_ids)>=title && (unsigned)(last-slot_ids)<games)
                end_title=(unsigned)(last-slot_ids)+1;
        }
        unsigned count=hb_fs_size("/Data/Pocket/Tests/run-once");
        if (games==ALL_GAMES && count) {
            char ids[ALL_GAMES];
            if (count>ALL_GAMES || hb_fs_read("/Data/Pocket/Tests/run-once",ids,count)!=count) {
                finished=true;message("Invalid test list");return;
            }
            unsigned seen=0;
            for (unsigned i=0;i<count;++i) {
                const char *slot=ids[i] ? strchr(slot_ids,ids[i]) : NULL;
                if (!slot) { finished=true;message("Invalid test game");return; }
                unsigned index=(unsigned)(slot-slot_ids);
                if (seen & (1u<<index)) { finished=true;message("Repeated test game");return; }
                seen|=1u<<index;
                order[order_count++]=index;
            }
            explicit_order=true;
            sonic_run=false;
            end_title=games;
        } else {
            for (unsigned i=title;i<end_title;++i) order[order_count++]=i;
        }
        title=order[0];
        for(unsigned i=0;i<order_count;++i) {
            result_path[19]=slot_ids[order[i]];
            if(!hb_fs_write(result_path,&result,sizeof(result))) {finished=true;message("Test folder unavailable");break;}
        }
    }
    if (!finished && sonic_run) { sonic_step(); return; }
    if(!finished && !play && !open_title()) complete(2);
    if(!finished && play) {
        hb_spoint_t t={0};
        if (turn) { t.down=true; t.x=119; t.y=20; }
        unsigned pages=plan.slot/5;
        if(selection<2*pages+1) {
            t.down=!(selection&1);
            t.x=selection<2*pages ? 208 : 110;
            t.y=selection<2*pages ? 315 : 54+48*(plan.slot%5);
            ++selection;
        }
        hb_shared->prepare_unload=game_unload;
        play(&t);
        game_unload=hb_shared->prepare_unload;
        hb_shared->prepare_unload=unload;
    }
    arcade_gl_present();
    if(finished || !play) return;
    unsigned now=hb_time_uptime_us();
    keep_active(now);
    if(submitted) {
        submitted=false; last_progress=now;
        if(sample_start && frame==sample_start) start=now;
        if(sample_start && frame==sample_start+plan.count) {
            result.frames=plan.count; result.us=now-start;
            result.status=plan.version==3 || !memcmp(result.checks,plan.expected,sizeof(result.checks)) ? 1 : 3;
            if (games==ALL_GAMES) {
                char file[]="/Data/Pocket/Tests/0.raw";
                file[19]=slot_ids[title];
                if (!hb_fs_write(file,previous,picture_width*picture_height*sizeof(*previous))) result.status=5;
            }
            if (capture_all || plan.rom_hash == 0x7d92205cu) capture = LANDSCAPE_READY;
            else complete(result.status);
        }
    } else if(now-last_progress>12000000u) { capture=NO_CAPTURE; complete(4); }
}
