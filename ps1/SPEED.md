# PS1 speed (branch ps1-rearmed)

Measured with `ps1/count-scene.py`: ARM instructions per PS1 update in the simulator, 20 updates after 5 warm-up. These are instruction counts, not device time. The simulator does not model caches, memory stalls or the LCD/GL driver.

| Scene | Base (M insns/update) | After | Ratio | GPU share before → after | Picture |
|---|---|---|---|---|---|
| Crash, N. Sanity Beach | 13.92 | 13.25 | 1.05× | 78.9% → 76.6% | bit-identical, 21/21 ref matches |
| Harry, Hogwarts hall | 12.36 | 12.23 | 1.01× | 73.0% → 68.1% | bit-identical, 25/25 ref matches |

Split of the base run: Crash is GPU 78.9%, GTE 10.3%, frontend+video 7.1%, MIPS CPU 2.3%, sound 1.4%. Harry is GPU 73%, GTE 9.4%, frontend+video 9.0%, MIPS CPU 6.8%, sound 1.8%.

## Findings
- The core is already PCSX-ReARMed. The ari64 ARM dynarec cannot fit: it needs 8 MB of memory tables, a 16 MB translation cache and a 1 MB hash table, plus ±32 MB branch reach. After a disc boots, the device has 142 KB of heap free (largest block 128 KB). Even a perfect dynarec could only save the MIPS CPU share, 2–7%.
- gpu_neon is unsafe here. It uses q8–q15, but the firmware saves only d0–d15, and Thumb-state VFP traps. It is also too large for the remaining span (about 15 KB of headroom).
- The software GPU is the bottleneck. Drawing triangles through GL ES 1.1 could give at most 1/(1−GPU share): about 4.7× for Crash and 3.7× for Harry, before the GL driver's own cost.
- Change shipped here: `GetTextureTransColGX_Dither` is now an inlined, table-free 5-bit ditherer with exactly the same output (`retail/dither.patch`).
- Next levers: specialise `drawPoly3TGEx4/Ex8` and `primPolyGT4`, remove `__divsi3` from triangle setup, and add an optional "no dither" mode.

`PCSX ?=` in the Makefile allows building against a private copy of nano-pcsx.
