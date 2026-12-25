/* The narrow interface between the NanoOS host and the PCSX glue library. */
#pragma once
#include <stddef.h>
#include <stdint.h>
enum { PS_UP = 1, PS_DOWN = 2, PS_LEFT = 4, PS_RIGHT = 8, PS_CROSS = 16, PS_CIRCLE = 32,
       PS_SQUARE = 64, PS_TRIANGLE = 128, PS_L1 = 256, PS_R1 = 512, PS_L2 = 1024, PS_R2 = 2048,
       PS_SELECT = 4096, PS_START = 8192 };
/* engine */
const char *ps1_core_start(const char *disc_dir);   /* folder holding disc.idx and 0000.bin... */
void ps1_core_frame(unsigned pad);
void ps1_core_set_dualshock(int on);               /* before ps1_core_start: 1 = analogue DualShock pad */
void ps1_core_stick(int x, int y);                 /* DualShock left stick, -32767..32767 (+x right, +y down) */
void ps1_core_prof(uint32_t out[6]);
void ps1_core_set_prof(int on);                    /* 0: stop timing the GPU, sound and CD calls */   /* us in: gpu draw, dma chain, spu, cd dma, gpu data writes */
void ps1_core_behind(int behind);                  /* 1 = host is late: let the core skip drawing */
int ps1_core_load_state(const char *path);          /* retro_unserialize a whole file; 0 on success */
const uint16_t *ps1_core_pixels(void);              /* 320x240 RGB565, pitch 320 */
unsigned ps1_core_period(void);                     /* us per frame */
unsigned ps1_core_audio(int16_t *out, unsigned max); /* drain stereo pairs at 44100 Hz */
/* device log: text on where the PS1 is (CD id, hacks, dynarec counters, CPU, CD, DMA, GPU, last core
   log lines); returns the length (at most cap - 1, NUL-terminated) */
unsigned ps1_core_diag(char *out, unsigned cap);
void ps1_core_stats(uint32_t out[8]); /* video frames, has picture, disc windows, disc us, disc errors, audio drops, card changes, heap peak */
/* host */
void *ps1_host_open(const char *path);
uint32_t ps1_host_size(void *f);
int ps1_host_pread(void *f, uint32_t offset, void *dest, uint32_t length);   /* bytes read */
void ps1_host_close(void *f);
uint32_t ps1_host_usec(void);
void ps1_host_mark(const char *s);   /* append a line to the report and publish it now */
char *ps1_core_card(void);   /* memory card 1, 128 KiB */
