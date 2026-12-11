/* PS1 GPU primitives on the MBX Lite (NanoOS gl2_nano), unai (CPU) as the fallback. */
#pragma once
#include <stdint.h>
struct nanoos_api;
/* 2 MB + 4 KB for PS1 VRAM in the game GPU arena: cached alias when it works, else uncached */
void *ps1gpu_vram(const struct nanoos_api *api);
#define PS1GPU_AUTO 0   /* per frame, whichever renderer measures cheaper */
#define PS1GPU_GPU  1   /* the MBX always (unai only for what it cannot draw, or after a fault) */
int  ps1gpu_start(const struct nanoos_api *api, int mode);   /* 0: the MBX is open (CPU mode: do not call) */
void ps1gpu_frame(void);                            /* after every emulated frame: auto's choice */
void ps1gpu_stop(void);                             /* back to unai (flushes first) */
int  ps1gpu_active(void);                           /* open and not faulted */
/* 0 prims, 1 draws, 2 scenes, 3 bg uploads, 4 cpu cmds, 5 blocks converted, 6 render wait us,
   7 readback us, 8 bg us, 9 convert us, 10 faults, 11 tex evictions, 12 hazard flushes, 13 last error,
   14 submit us (replay into the FIFO), 15 cpu cmds: area too big, 16 mask bit, 17 other, 18 tiles,
   19 store-full flushes, 20 cmd_list us on the GPU path (record), 21 alias in use */
/* 39 frames on the MBX, 40 renderer switches (auto), 41/42 last probe's unai/MBX us per frame, 43 mode
   (1 auto, 2 gpu), 44 clear-only scenes filled on the CPU, 45 probes, 46 auto's home is the MBX */
#define PS1GPU_STATS 56   /* 54: scenes drawn through the render queue (PS1GPU_QUEUE), 55: queue failures (3 turn it off); 49-53: the last CPU-drawn command (3 words), its draw area; 47: scenes started from a kept background (PS1GPU_BG_KEEP), 48: from a CPU fill (PS1GPU_FILL_CLEAR);  26-37 mbx_timings at the last failure, 38 retried tiles */   /* 22-25: last tile geometry, failure (b=begin|e=end+us), gl2 error site, vertices */
void ps1gpu_stats(uint32_t out[PS1GPU_STATS]);
