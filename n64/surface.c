#include "hb_sdk.h"
#include "hb_heap.h"
#include "hb_shared.h"
#include "hb_raw_surface.h"
#include "port.h"
#include "../fps-hud.h"
#include "cartridge.h"
#include <stdbool.h>
#include <string.h>

extern const uint8_t *hb_font8x8_glyph(char ch);
static bool running, choosing, show_counter;
static fps_meter_t fps;
static uint32_t *lcd;
void *n64_alloc(unsigned size) { return hb_os_alloc(size); }
void n64_free(void *p) { hb_os_free(p); }


static void dot(int x, int y, uint32_t color) { lcd[x*240+239-y] = 0xff000000u | color; }
static void text(int x, int y, const char *s) {
    for (; *s; ++s, x+=8) {
        const uint8_t *rows=hb_font8x8_glyph(*s);
        for (int j=0; j<8; ++j)
            for (int i=0; i<8; ++i)
                if (rows[j] & (128u>>i)) dot(x+i,y+j,0xeeeeee);
    }
}
// Use the Nano clock. Repeated game pictures leave the changed count stationary.
typedef struct { uint32_t changed, frames, elapsed; } picture_sample;
static picture_sample current, completed;
static uint32_t window_start;
static bool have_picture;

static char *digits(char *out, uint32_t n) {
    char reversed[10];
    unsigned used = 0;
    do { reversed[used++] = '0' + n % 10; n /= 10; } while (n);
    while (used) *out++ = reversed[--used];
    return out;
}

static char *append_text(char *out, const char *value) {
    size_t size = strlen(value);
    memcpy(out, value, size);
    return out + size;
}

static void save_fps(void) {
    picture_sample sample = completed.elapsed ? completed : current;
    if (!sample.elapsed) return;
    char report[256] = "game=";  // Cartridge names are bounded to 127 bytes in the picker.
    char *out = append_text(report + 5, n64_cart_name());
    out = digits(append_text(out, "\nchanged_pictures="), sample.changed);
    out = digits(append_text(out, "\nframes="), sample.frames);
    out = digits(append_text(out, "\nelapsed_us="), sample.elapsed);
    uint32_t tenths = ((uint64_t)sample.changed * 10000000 + sample.elapsed/2) / sample.elapsed;
    out = digits(append_text(out, "\nfps="), tenths/10);
    *out++ = '.';
    *out++ = '0' + tenths%10;
    *out++ = '\n';
    hb_fs_write("/Data/N64/fps.txt", report, (unsigned)(out-report));
}

static int close_game(void) {
    save_fps();
    n64_cart_close();
    n64_close();
    running=false;
    return 1;
}
static void start_game(void) {
    hb_raw_fill(0);
    running=n64_open();
    if (!running) { text(85,103,"Could not open cartridge"); return; }
    text(72,108,"Starting Nintendo 64...");
    text(20,150,"^"); text(3,178,"<"); text(40,178,">"); text(20,206,"v");
    text(390,145,"START"); text(381,198,"B"); text(414,174,"A");
}
void hb_raw_init(int w,int h) {
    show_counter=fps_enabled();
    lcd=hb_raw_fb();
    if (!lcd || w!=240 || h!=432) return;
    hb_shared->prepare_unload=close_game;
    choosing=n64_picker_open();
    if (!choosing) start_game();
}
void hb_raw_frame(const hb_spoint_t *t) {
    if (choosing) {
        if (n64_picker_touch(t)) { choosing=false; start_game(); }
        return;
    }
    if (!running) return;
    unsigned mask=0;
    int sx=0,sy=0;
    if (t->down) {
        int x=t->y, y=239-t->x;
        if (x<60 && y>=124) {
            int dx=x-26, dy=182-y;
            if (dx>10) { mask|=0x0100; sx=75; }
            if (dx< -10) { mask|=0x0200; sx=-75; }
            if (dy>13) { mask|=0x0800; sy=75; }
            if (dy< -13) { mask|=0x0400; sy=-75; }
        } else if (x>=374) {
            if (y>=125 && y<164) mask|=0x1000;
            if (y>=164) mask|=x<402?0x4000:0x8000;
        }
    }
    n64_keys(mask,sx,sy);
    unsigned initial=n64_frames, start=hb_time_uptime_us();
    for (unsigned i=0; i<383 && initial==n64_frames && !n64_error; ++i) {
        n64_step(8192);
        if ((unsigned)(hb_time_uptime_us()-start)>=10000) break;
    }
    if (n64_error) { running=false; hb_raw_fill(0); text(75,112,n64_error==2?"Not enough memory for this game":"N64 core stopped"); return; }
    if (initial != n64_frames) {
        bool changed = false;
        // Sixteen rows keep both the landscape source and rotated screen writes local.
        for (unsigned y=0; y<240; y+=16) {
            for (unsigned x=0; x<320; ++x) {
                uint32_t *dest = lcd + (56+x)*240 + 239-y;
                const uint16_t *source = n64_picture+y*320+x;
                for (unsigned row=0; row<16; ++row) {
                    unsigned v = source[row*320];
                    uint32_t color = 0xff000000u | ((v&0xf800)<<8) | ((v&0x7e0)<<5) | ((v&31)<<3);
                    if (dest[-(int)row] != color) {
                        dest[-(int)row] = color;
                        changed = true;
                    }
                }
            }
        }
        if (!have_picture) {
            have_picture = true;
            window_start = hb_time_uptime_us();
            return;
        }
        ++current.frames;
        current.changed += changed;
        if(show_counter && changed) ++fps.changes;
    }
    if (have_picture) {
        uint32_t now = hb_time_uptime_us();
        if(show_counter) { fps_tick(&fps,now); fps_number(fps.value,4,5,dot); }
        current.elapsed = now - window_start;
        if (current.elapsed >= 10000000) {
            completed = current;
            current = (picture_sample){0};
            window_start = now;
        }
    }
}

/* Newlib math needs thread-local errno; this surface runs on one thread. */
int *__errno(void) { static int math_errno; return &math_errno; }
