# Project status

The living context file for anyone (person or agent) picking up work on Arcade. Keep it current:
update it in the same commit as any change that moves a feature, fixes a bug, changes what is on
the test iPod, or opens a new problem. Newest facts win; delete what is no longer true.

Last updated: 2026-12-25

## Where the work is

| Branch | What it is |
|---|---|
| `claude/project-thread-62xf5v` | **Active development branch.** Everything below is on it. |
| `main` | v1.0 plus c3cb750 (2026-12-18: NanoOS storage FAT support, mount fixes for the 16GB disk error, Arcade library paths). The active branch has merged main; main does not have the active branch's work yet. |
| tag `v1.0` (4b9d214) | Released 2026-12-11. `dist/arcade-1.0.zip` and `dist/arcade-beta-1.0.zip`. |

Rules for this repo:
- Commit author: `~~subs <5957020+SubhanHabib@users.noreply.github.com>` (set in the repo's git
  config). No AI attribution lines in commits or files.
- Never commit game files, disc images, BIOS files or `.claude/`.
- Debug info and FPS overlays stay off by default. No save states in v1. No features the owner
  has not asked for.
- Work in small builds that can be tested on the iPod, and say which Debug overlay numbers to read.

## The two apps

- **Arcade** (stable): GB/GBC, NES, SNES, GBA, Genesis, Master System, Game Gear. Data in
  `/Apps/Data/Arcade`. On the test iPod it is still the v1.0 build.
- **Arcade Beta**: all of the above plus PS1 and N64. Data in `/Apps/Data/ArcadeBeta`. This is where
  new work is tested.

## Changes since v1.0

### N64 (Mario Kart 64 is the benchmark)
- GL renderer: async draw queue, draw merging, faster copy of the finished picture.
- Deferred frame collect and direct LCD output, **on by default** (`N64_DEFER_COLLECT`,
  `N64_DIRECT_OUT`).
- Less CPU time in Mario Kart 64 (skips audio synthesis work, links dirty blocks).
- Touch controls drawn from recorded runs (`N64_PAD_RUNS`, on by default).
- Optional frameskip (`N64_FRAMESKIP`), off by default.
- NanoEmu test knobs: `N64_EMU_PULSE_FROM`, `N64_EMU_NO_INPUT`.

### PS1
- Renderers: fewer uploads, binning, lines and write-back speedups in the MBX (GPU) renderer; ARM
  assembly for common software-renderer spans (`NANO_UNAI_ASM_G8`).
- Dynarec: guard against running stale compiled code; checks at frame-ending interrupts.
- Per-game hacks in `.deps/nano-pcsx-drc/libpcsxcore/database.c`:
  - `drc_smc_strict_db`: Gran Turismo 1/2 serials (incl. Greatest Hits, Platinum, PSone Books)
    get strict self-modifying-code checks.
  - `drc_gte_exact_db`: Gran Turismo 1 gets exact GTE maths.
- CD-ROM: ported upstream seek-stuck fix and LocL reset.
- Diagnostics: `/Data/PS1/debug.log` stall log when Debug info is on (not yet seen working on the
  device), `nano_core_diag()` / `ps1_core_diag()` text dumps, last probe on the Debug overlay.
- Build switches for A/B testing (all off by default): `PS1_FORCE_UNAI`, `PS1_FORCE_GPU`,
  `NANO_SMC_STRICT_ALL`, `NANO_SMC_STRICT_NONE`, unai dithering and auto frameskip defines.

### Storage and the Arcade app
- **Accented and non-Latin file names** (`hfs.c`, `fat.c`): paths are UTF-8, and HFS+ and FAT32
  list and open such names (before, both skipped them). Only ASCII letters ignore case. Needs the
  kernel, front end and cores rebuilt together for the change to apply everywhere.
- **"No games until restart" fix** (`.deps/NanoOS/runtime/storage/mount.c`, 75b6611): after a big
  copy from a Mac, the iPod firmware can reuse its old checkpoint (index) block for new data before
  writing the next checkpoint. The reader stopped with `mount rc -8` (stage 4, replay). It now
  replays that block like other reused blocks and mounts the disk read-only. Only the current root
  block is still fatal. Host test in `test_mount.c` covers it. Needs kernel and front end rebuilt
  (the kernel hands its mount to apps).
- **ROMs under their own names** (`library.h`): every `Data/<console>` folder and its direct
  subfolders (not `Games`) is scanned: `.gb .gbc`, `.gba`, `.md .gen .bin`, `.nes`, `.sfc .smc`,
  `.sms .gg .sg`, any letter case. The name shown is the file name without the extension, accents
  dropped for the ASCII fonts, `?` for other scripts. `Games/NN` slots and `library.txt` work as
  before. Limits: 200 loose files a console (PS1 and N64 stay at 40, ASCII names only, N64 top
  folder only), 1024 games, 255 bytes of path. Interleaved `.smd` is not supported.
- The GB, NES, SNES, GBA, Genesis and SMS/GG cores open exactly the file Arcade picked, so they
  must be updated together with the front end (old cores only know the numbered slots).
- Tested 2026-12-18: scan and open on macOS-made FAT32 and HFS+ images (host), and in NanoEmu a
  launch of a loose, mostly accented file on each of GB, NES, SNES, GBA, Genesis, SMS, GG.
  **Not yet tested on the iPod**. `test_storage.py` stops while
  compiling `test_mount.c` (a warning in unchanged code); `test_fat.py` not run (no mtools).
- **Native saves on all nine consoles** (2026-12-25, after 1.1, both apps): battery saves, and a
  memory card per game on PS1, in ordinary files beside the games (list in the README). No save
  states. How it works:
  - NanoOS can only overwrite whole sectors of a file that exists, so games save into a fixed
    holding file, `/Data/ArcadeSaves.bin` (12 slots, `sdk/include/nano_saves.h`,
    `ns_game_write_page` in `sdk/src/storage/game.c`). A torn save leaves the one before it.
  - The launcher makes that file and, each time Arcade opens, copies the saves to their own files
    with RetailOS's file calls and reads them back (`launcher/saves.c`). Files on the disk are
    therefore current only after Arcade has been opened again.
  - The cores use `.deps/nano-gamekit/saves.h`: written 2 s after the last change, at most every
    10 s, and on Home or pause. The pause menu shows a red note when saving has a problem.
  - Not saved: the Game Boy clock (RTC). Only PS1 memory card 1 is kept.
  - Tested on the Mac only: `tools/savetest` (28 runs in NanoEmu), `launcher/tests/test_saves.sh`,
    `test_write_page.c`. **No save has been written on a real iPod.** Test there first with a Game
    Boy game, then one of each console; have a backup of the iPod's `Data` folder.
  - N64 can miss a short Home press: in NanoEmu, 9 of 36 presses of 60 to 300 ms did nothing, 0 of 60
    at 800 ms (Game Boy: 0 of 12 at 60 ms). The game just runs on and the save is not affected.
    `run.py` therefore holds Home for 800 ms. Likely cause: the N64 loop reads input only between
    slices of emulation. Not checked on the iPod, or whether it is older than the saves work.
    2026-12-25: cause confirmed in the code: the loop reads Home once per picture, and a picture can
    take 50 ms or more (Game Boy reads it every 16 ms). `N64_HOME_POLL=1` (off by default, build with
    `CPPFLAGS=-DN64_HOME_POLL=1`) also reads it every 8 ms inside the slice. It compiles, but NanoEmu
    cannot show it matters: the test games run so fast that old and new both passed 18 of 18 presses at
    60 ms (new 17 of 18 at 20 ms, old 18 of 18), so the earlier 9 of 36 misses did not reproduce. Its cost
    on the iPod is not measured. `SAVETEST_HOME_MS` sets how long `run.py` holds Home (default 800).
  - Launcher, front end and cores must be updated together. The kernel is unchanged (06b4afd6).
    Built into `build/stage-stable` and `build/stage-beta`; the 1.1 trees are in
    `build/stage-*.prev-1.1` on the owner's Mac, and the 1.1 zips do not have saves.
- **0 games:** the disk report now starts with what `Data` and each console folder hold.
- `nano_fs_read_only()` in the SDK. Arcade shows "Saving off until you restart the iPod" when the
  mount is read-only, and Rescan now retries a failed mount.
- Author credit: "by NotSoConceptual" on the start screen, "Arcade 1.0 by NotSoConceptual" at the
  end of Settings (`ARCADE_AUTHOR` in `arcade.c`). There is no About screen.

## Current state on the test iPod (Arcade Beta)

| Game | State |
|---|---|
| Mario Kart 64 | 18-21 fps in races (was 12.3). Short tests only. |
| Crash Bandicoot | About 18 fps in levels, no graphics glitches seen. |
| Gran Turismo (USA) Rev 1 | **Not working.** With strict SMC checks it crawls (about 5 fps of emulation, nothing drawn). The build on the iPod (`NANO_SMC_STRICT_NONE`) runs at full speed, 60 fps, but the screen stays black where the race should start; waiting on the owner to say if the race ever appears. Under the interpreter the race loads. The interpreter files in its folder were renamed to `.prev-20261212-215358`. |

Installed builds (Arcade Beta, 2026-12-12 22:53): front end 63dc6816, kernel 36eaee30, PS1 68a2f633
(built with `GLUEFLAGS=-DNANO_SMC_STRICT_NONE`), N64 e8097824. sha1s depend on the compiler: this
Mac uses arm-none-eabi-gcc 12.3.1 (STM32CubeCLT); builds made with GCC 16 do not match byte for byte.

Own-name ROM build installed 2026-12-18 21:13 on **both** apps (front end, kernel, seven cartridge
cores; sha1s: beta front end 2e8177d0, kernel 06b4afd6). Replaced files are `.prev-20261218-211348`
(Arcade) and `-211349` (Beta). Before this, stable had "Test build 8" (2026-12-17, built in another
chat), not v1.0. The 29 numbered-slot games were renamed to their `library.txt` titles in each
console folder (`Genesis/Game.md`, a copy of Sonic 1, is now `.prev-20261218-211356`); undo with
`build/undo-rename-20261218-211356.sh` (on the owner's Mac, iPod mounted). Not yet tried on the device.

## 1.1 release (built 2026-12-18, not published)

`dist/arcade-1.1.zip` and `dist/arcade-beta-1.1.zip`: clean rebuild of the active branch with
arm-none-eabi-gcc 12.3.1, app bundle taken unchanged from the 1.0 zips. The PS1 core uses the
default flags (no `NANO_SMC_STRICT_NONE`), unlike the build on the test iPod. Both boot to the
library in NanoEmu; these exact files have not run on the iPod. The test-build label is gone and the
version reads 1.1. Release notes: [RELEASE-1.1.md](RELEASE-1.1.md). Publishing the GitHub release
and merging into `main` wait for the owner's OK.

## Open issues

1. **Gran Turismo race start**: see above. Next step depends on whether the race appears with
   strict SMC off. If it does, make "no strict SMC for GT" the default (drop it from
   `drc_smc_strict_db`). If not, compare the dynarec against the interpreter at the race load.
2. **16GB unit, disk error that a restart does not clear** (v1.0 user, Debug line `mount rc -8 st 1.0`):
   addressed on `main` by c3cb750 (context search and log replay for the 1064x256 layout, host test
   `test_mount_1064.c`, which passes here) and merged into the active branch. Not yet tested on the
   iPod or released. That commit also adds FAT support (`fat.c`; `test_fat.py` needs mtools).
   2026-12-18 tester report from "Test build 8" (a build made in another chat; its source is not on
   GitHub, `main` still says "Test build 2"): the disk now mounts (`rc 0 st 5`), as FAT32 (16 KB
   clusters, 4 KB sectors, MBR partition at +0x3F after the 0xC040 prefix), so the mount fix works.
   New problem: 0 games. `L 1/1 rc -1`: of the two folders Arcade lists (`/Data/MasterSystem`,
   `/Data/GameGear` in the stable app) one opened and one failed, and no fixed-slot
   `/Data/<console>/Games/NN/cart.*` file was found. Likely the tester's folder layout differs from
   what Arcade expects; need a listing of the tester's `Data` folder. Test build 8 = c3cb750 with
   the label changed (strings and file list match a rebuild; size differs by compiler only).
   Host check 2026-12-18: a FAT32 image made by macOS with `/Data/GameBoy/Games/00/cart.bin`,
   `/Data/NES/Games/00/cart.bin` and `/Data/MasterSystem/<name>.sms` opens and lists correctly
   through partition.c/hfs.c/fat.c (any letter case); a missing `/Data/GameGear` gives the same
   `L 1/1` pattern. So FAT lookup works; the tester's files are not where or named as expected.
   Layouts that gave the tester's exact `0 games L 1/1 rc -1` on build 8: loose GB/NES ROMs,
   zipped ROMs, non-ASCII names, games two folders deep, `Data` inside another folder, or empty
   folders. Loose ROMs and non-ASCII names now work (not yet on the iPod); for the rest, the new
   disk report lists what is in `Data`, so ask the tester for a photo of it.
3. The "No games" fix is not in the stable app or in a release yet.
4. `/Data/PS1/debug.log` stays empty on the device.
5. Not yet confirmed on the iPod: tilt steering after rotating mid-game, Donkey Kong 64.
6. `main` needs the active branch merged, then a v1.1 release.

## Build and install

Full setup is in [BUILDING.md](BUILDING.md). Short form, from the repo root:

```sh
# PS1 library (UNAI renderer + dynarec)
make -C .deps/nano-pcsx-drc -f "$PWD/.deps/ps1-gpu-nanoos/drc/drc.mk" fpic= ARCH=arm \
  BUILTIN_GPU=unai GPU_UNAI_NO_OLD=1 TARGET=nano-pcsx.a nano-pcsx.a
# PS1 core (add GLUEFLAGS=-D... for A/B switches)
cd .deps/ps1-gpu-nanoos && make DRC=1 BUILD=build-arcade
# N64 core
cd .deps/n64-mupen-nanoos && make -j8 BUILD=build-arcade build-arcade/game.bin
# kernel
make -C .deps/NanoOS KERNEL_DEFS=-DNANOOS_GAME_PROFILE
# Beta front end
make -C .deps/arcade-nanoos BUILD=build-beta ARCADE_DATA=ArcadeBeta frontend
# stage and install (iPod mounted at /Volumes/iPod)
tools/stage.sh beta <path to NanoApps>
tools/deploy.sh beta
```

`deploy.sh` never deletes on the iPod: replaced files are kept as `.prev-<timestamp>`. Compare every
copied file with `cmp` afterwards, and eject (`diskutil eject /Volumes/iPod`) only when no other copy
is running.

Storage tests (host):

```sh
cd .deps/NanoOS/runtime/storage
cc -std=gnu99 -O1 -w -I. -I.. test_mount.c mount.c sftl.c disk.c handoff.c -o /tmp/tm && /tmp/tm
```

## PS1 dynarec against the interpreter (2026-12-25, NanoEmu, no game data)

`tools/ps1diff/ps1diff.py` runs a made-up PS1 program twice on the same core build (dynarec, then
`<disc>.interp`) and compares what it writes to the card: 10 self-modifying-code cases and every GTE
command (31 commands, 3 input sets each, all 64 registers including FLAG). Needs `tools/savetest/build.sh`
once; `--smc` adds `<disc>.smc`; `--build` picks another core build dir. Results:

- **Self-modifying code.** Default build (no per-store checks): 5 of 10 cases differ. Patching a routine
  that already ran, without a FlushCache, keeps running the old code (also from the middle of a block, and
  fresh code overwritten a second time). With FlushCache all match. With the strict checks (`.smc`) all 10 match
  the interpreter. This is the known Gran Turismo mechanism.
- **GTE, shipped hacks.** 60 of 93 command runs differ. Two causes, found by turning the hacks off one at a
  time (`make ... GLUEFLAGS=-DNANO_DRC_HACKS_OFF=N`, bit 0 gteregsunneeded, bit 1 nogteflags, bit 2 nostalls; the
  glue is only rebuilt that way, `CPPFLAGS` does not reach it):
  1. `nogteflags`: the FLAG register always reads 0 (interpreter: real overflow bits). Intended.
  2. `gteregsunneeded`: at the end of a compiled block every GTE register is treated as unneeded
     (`pass2b_unneeded_regs`, `gte_u_unknown`), so IR1-3 (and IRGB/ORGB) written by OP, SQR, DPCS, INTPL, MVMVA
     are never stored if the next read is in another block (after a call or branch). RTPS/RTPT/NC* happened to
     survive. The interpreter's output matches a Python model of OP and SQR exactly; the dynarec's does not.
  With both hacks off, dynarec = interpreter on all 93 runs.
- Interrupt timing, from the code only (no game pace to test with). `psxclock` 57 gives `cycle_multiplier`
  10000/57 = 175, which is `CYCLE_MULT_DEFAULT`, so events are not sped up. `icache_emulation` off and
  `nostalls` only drop cache and memory wait cycles. A game that polls a device with a loop-count timeout
  could see a difference, but nothing in the code points at one for Gran Turismo. `-DNANO_DRC_HACKS_OFF=4`
  (nostalls back on) is the A/B if wanted.
- Not tested: the `drc_gte_exact` per-game path (it is the same as hacks off for that game).
- **Black-race logging (not run on the device).** With Debug info on, each stall block in
  `/Data/PS1/debug.log` and the report now also has a `gpu status` line (GPU status register and its
  display-blanked bit, display size and source, draw area E3/E4/E5, and how many of 1200 VRAM samples in the
  display rectangle are non-zero) and the renderer's prims/draws/scenes/CPU-command counts. If the race stays
  black this tells whether the game never draws (prims 0), draws but blanks the display (blank 1), or draws
  and shows (vram lit high but the picture is black). Compiled only; the stall path has not been run.

## PS1 renderer showing 0% on the MBX in Crash (from the code, 2026-12-25)

In auto mode (`ps1_gpu.c`, `ps1gpu_frame`) the MBX is home at start, the first probe of unai comes after 30
frames, and a renderer only takes over when its probe average is cheaper than home by 1/16 plus 0.2 ms. A probe
of the MBX used to be ended as lost on **one** frame slower than 4x home + 8 ms; the first MBX frame of a probe
is cold (texture uploads), so it was lost nearly every time and the game stayed on unai: a share near 0%, with
`sw 0`. That rule was changed to the average of 2 or more counted frames in 030f39d (2026-12-12 21:20), which is
before the 22:53 install, so the build on the iPod should no longer do this. Not proven: NanoEmu's MBX is too
slow and there is no Crash data here to show the share. What settles it on the iPod is the Debug exit page,
line `gpu auto N% sw S c/g A/B f F r R p P/L` (N the share of frames on the MBX, S the switches, A/B the last
probe in ms for unai/MBX, F faults, P probes of which L were stopped early). If N is still about 0 with L
close to P, the lost rule still triggers; `PS1_FORCE_GPU=1` (MBX only) gives the A/B speed.

## `/Data/PS1/debug.log` empty (from the code, 2026-12-25)

What the code does: the file is written only with Debug info on, only if `/Data/PS1/debug.log` exists as a
zero-filled 32768-byte file (`ns_save_open` refuses any other size), at a stall (no new picture for 2 s, or
black for 5 s, after 120 frames) and once on Home (`DLOG_ON && dlog_state >= 0`, so Home alone writes it even with
no stall). A write is a NanoOS journal append (`ns_save_store`, the same path as the native saves), which
needs `g->io.program`, a writable (not read-only, not recovered) mount, and the file's 8 sectors at distinct
addresses. So an unchanged file means one of: Debug info was off for that run; the run was left by a crash or
power-off, not Home; the file was not exactly 32768 bytes (the report then says `DLOG missing`); the store
failed (`dlog_state` goes to -1 and the report says `DLOG store rc/us`); or the Mac reads the file's old
sectors (the journal write has not been verified from a Mac read on any console yet, saves included).
Added: the Debug exit page's `secs ... idle` line now ends with `log oA sB wC`: A the open result (0 or 1
good, 99 never tried, negative failed), B the last store result (0 good), C the writes made. One photo of that
page after a Debug run settles which case it is.


## Counting instructions instead of guessing (2026-12-25, NanoEmu)

`tools/insncount/` is a QEMU plugin that counts the ARM instructions NanoEmu runs, per translation block;
`report.py` maps them to function names in the core's ELF. NanoEmu's timing means nothing, but its instruction
counts are exact for the real ARM code, so it ranks routines. Build once with `make -C tools/insncount`; the
benchmarks pass `-plugin` through `SAVETEST_QEMU_ARGS` (hook in `tools/savetest/run.py`) and dump a window by
creating `PREFIX.dump`.

**PS1 (`ps1bench.py`)**: a made-up MIPS program draws one synthetic scene over and over (clear, 40 flat and 40
gouraud triangles, flat/gouraud/semi-transparent quads, 15/8/4 bit textured triangles and quads, 100 sprites,
large triangles) with the UNAI renderer, while 8 SPU voices play with reverb. Where the CPU instructions go
(about 6.2e9 in a 10 s window, UNAI only, so the MBX's CPU-side work is not in it):

| share | routine |
|---|---|
| 10.5% | `poly_8bp_lgd0m0std_asm` (already ARM asm) |
| 10.0% | `gpuDrawPolyGT8` (C, per-scanline setup around the asm spans) |
| 9.0% | `__divsi3`, the libgcc software divide (no divide instruction on this CPU), about 72 instructions a call |
| 8.2% | `gpuDrawPolyG8` |
| 6.9% | `gpuDrawPolyFT8` |
| 5.8% | `gpuPolySpanFn<225>` |
| 5.3% | `poly_utx_g1d0m0std_asm` |
| the rest | the other asm span routines, `jump_handler_write32` 2%, `memcpy` 2%, GPU fill 1.8%, `renderer_do_cmd_list` 1.9% |

The SPU (`do_samples`, `mix_chan_rvb`, `decode_block`) is under 1% in this test, so the audio is not where PS1 time goes.
The scene is small-polygon heavy, so the divide share is higher than it would be in a game with big polygons.

**Candidate 1, `NANO_UNAI_FASTDIV` (off by default, `plugins/gpu_unai/gpu_unai_nano.h`)**: the polygon edge slopes
(`GPU_FAST_DIV`) use a 2048-entry reciprocal table (8 KB, filled in `renderer_init`) for divisors below 2048 and
dividends below 2^21, and the real divide otherwise. Proven equal to C `/` for every pair in that range, both signs
(`tools/insncount/fastdiv_test.c`, 1.7e10 cases, 0 wrong), and the picture of the same 20 scenes is byte-identical
in NanoEmu with the flag on and off. Instructions per scene: the whole core goes from 32539 to 30176 per
`gpuDrawPolyG8` call (-7.3%); divide calls drop from 40.8 to 1.8 per such polygon. What is NOT measured: the real
cycle cost on the iPod (cache pressure of the 8 KB table), so it stays off until timed. To try it, build the
library with `-DNANO_UNAI_FASTDIV=1` (or change the default in `gpu_unai_nano.h`); only effective when the UNAI
renderer draws (renderer.txt `cpu`, or auto on the CPU side).

**N64 (`n64bench.py`)**: a cartridge hands an RDP list (shaded and flat triangles, fill rectangles) to the RDP once a
frame. Result: NanoEmu has no MBX, so the core falls back to the software RDP (rokuyon) and that is what was
profiled, not the shipped gles2n64/MBX path. In that fallback `RDP::drawPixel` is 21%, and a software divide
(`__udivsi3`) 27% (18M calls for 11M pixels), the rest is the test's own wait on the VI line counter (not
a real cost). The shipped path, the RSP HLE and the audio ucode could not be measured: they need either the MBX
or a real game's microcode. So for N64 there is no ranking of what runs on the iPod, and nothing was changed.

**Candidate 2, `PS1_FAST_PICTURE_COPY` (off by default, `GLUEFLAGS=-DPS1_FAST_PICTURE_COPY=1`, `engine/glue.c`)**: the
core copies the 320x240 picture (153600 bytes) every frame with `memcpy`, and this libc (newlib-nano) copies by
byte: 921,600 instructions a frame in NanoEmu, 2% of the whole synthetic run. With an ldm/stm loop it is about 19,000
(the rest of `video()` included). Same bytes (the picture of 20 scenes is identical, md5 equal). Not timed on the
iPod; at 18 fps the saving is 17M instructions a second, which should be a few percent of the CPU.

What the ranking left alone: the ARM asm span routines (already asm, and each is per-pixel work), the per-scanline C in
`gpuDrawPoly*` (about 60 instructions a scanline, nothing obviously wasteful), `blit` (already restructured for the
uncached panel, 8 instructions a pixel), the SPU (<1%). `jump_handler_write32` at 2% is the test's own
one-word-at-a-time GPU writes, not a real cost (games use DMA). The CPU emulation (dynarec, GTE) is not in this
test at all: it needs a game's code.

**Second round (2026-12-25 night).**

- *Gran Turismo exact GTE.* Nothing to build: Gran Turismo 1 (`SCUS94194`, `SCES00984`, `SCPS10045`, `SCPS91128`,
  `SCPS91301`) is already in both `drc_gte_exact_db` (no `gteregsunneeded`/`nogteflags`) and `drc_smc_strict_db`
  (every store checked), since commit 14abaaa. The path itself was tested here: a build with `-DNANO_GTE_EXACT=1`
  (exact GTE for every game, the same flag the per-game list sets) matches the interpreter on 93 of 93 GTE runs; the
  self-modifying-code cases still differ there, because the strict store checks are a separate switch, on for
  Gran Turismo. The 5 SMC cases that differ without it are all "patch a routine that already ran, with no FlushCache";
  with strict checks all 10 match. Gran Turismo can hit them (it unpacks code into RAM with CPU stores), which is why
  it has strict checks. Not covered: code written by DMA instead of CPU stores (no test; the dynarec's DMA
  invalidation was not examined).
- *PS1 per-polygon setup and the span routines.* Decided against a change. After the fast divide only 0.6% of the
  instructions are divides. The per-scanline C in `gpuDrawPolyGT8/G8/FT8` costs about 110-150 instructions a scanline
  against about 335 for the asm span it calls on this scene (small polygons, so over-weighted); trimming it would
  gain 1-2% of the whole core at best and each variant has to be proven identical across every polygon type. The ARM
  spans (`poly_*_asm`) are already hand-written asm. `gpuPolySpanFn<225>` (5.9%) is the C fallback for 16 bit
  textured gouraud, which games rarely use, so it is over-weighted by this scene too. Nothing built.
- *N64 CPU / dynarec (`tools/insncount/n64cpubench.py`).* A made-up loop (ALU, byte/half/word and 64 bit memory,
  `jal`/`jr`, FPU, a data dependent branch) runs from cached RAM. About 206 host instructions an iteration for about
  45 guest instructions (4-5 host per guest), and 100% of it is in the generated code: no time in `get_addr_ht`,
  `jump_vaddr` or interrupt handling. One finding: a call made with `bal` (a rare compiler output) does not fill
  the dynarec's return-address table, so every return goes through `get_addr_ht` (+15 instructions an iteration,
  +7%); `jal` does. Compilers emit `jal`, so no change. Jumps through a register other than `$ra` always take the
  hash lookup (about 25 instructions); not worth changing. Polling a VI register (`VI_CURRENT`) costs about 115
  host instructions a read through the generic memory path; it only matters when a game spins on it. The soft RDP's
  divides (`__udivsi3`) are not on the shipped path. What cannot be measured here: the gles2n64/MBX path, the RSP
  ucode and the audio (all need a real game).
- *Test builds.* `docs/TEST-SHEET.md` lists four device cores (PS1 base, PS1 with both speed switches on, N64 base,
  N64 with `N64_HOME_POLL`), which game to run and which numbers to read.

**Third round (2026-12-26, after midnight).**

- *Code written by DMA over code that already ran (`tools/ps1diff/ps1diff.py`, new tests 14-22).* The test program
  writes a routine with CPU stores, runs it, then replaces it (whole routine, and one instruction of it) with
  words that go RAM -> VRAM -> RAM through GPU DMA channel 2, and runs it again, including code that had run many
  times. Dynarec and interpreter give the same answers in all 9 cases, and the answers are the new code's. Both
  the default build and the exact-GTE build were run (the dynarec calls `psxCpu->Clear` after every DMA that
  writes RAM: GPU, SPU, MDEC and CD in `psxdma.c`, `mdec.c`, `cdrom.c`). CD DMA (channel 3) itself is **not**
  tested: a version that reads a disc sector with raw CD controller commands (`--cd`) hangs the program in
  NanoEmu, cause not found (the hang is inside the program or the core's CD emulation; it also hangs the
  interpreter run), so it is parked behind the flag. It uses the same `Clear` call as GPU DMA, but it is a different
  path, so this stays an open gap.
- *GBA (gpSP) instruction counts (`tools/insncount/gbabench.py`, cartridge `gbabench.c`).* Two scenes, counted in
  NanoEmu per emulated frame (window total divided by frames, frames = scanline runs / 160). Tile game (4
  backgrounds, 128 sprites, blending, DirectSound): about 6.4M host instructions a frame, of which the picture blit
  (`blit` in `gba_main.c`, 240x160 to 360x240, about 1.6M) is 25%, `render_scanline_text` 21%, `render_object` 11%,
  the dynarec code 10%, blending 7%. Bitmap scene (mode 4, heavy game logic, 3.6M a frame): the blit is 47%.
  New: `GBA_FAST_BLIT=1` (off by default, `CPPFLAGS=-DGBA_FAST_BLIT=1`, code in `src/gba_blit.h`): same pixels
  (checked on the host against the old code with `tools/insncount/gbablit_test.c`, 40 rounds, whole framebuffer),
  2.25 times fewer colour conversions because the 1.5x scale repeats source columns and rows. Blit about 1.6M down
  to about 0.45M a frame; whole frame in the tile scene 6.4M down to 4.2M, 35% fewer instructions. This is the
  largest instruction saving found so far. What the iPod does with it depends on cache and bus behaviour that
  instruction counts do not show (the picture buffer is read from cached RAM, the framebuffer is written in
  column order as before): read the `blit` number on the Debug speed page. Device builds of both in
  `build/test-builds/GBA-A-base` and `GBA-B-fastblit` (not in git).
- *SNES (snes9x2002) instruction counts (`tools/insncount/snesbench.py`, a made-up 65816 cartridge assembled by the
  script itself: mode 1, three backgrounds with random tiles, 128 sprites, colour math, DMA and per-frame logic).*
  Per emulated frame about 7.2M host instructions plus the front end. Ranking: tile drawing (`DrawTile16`,
  `DrawTile16Add1_2`, in total about 42%; this scene is a worst case with colour math on every layer and random
  tiles), picture blit about 16%, 65816 CPU and SPC700 about 13%, the on-screen controls (`ap_replay`, `pad_base`)
  about 8%. The tile renderer is already the hand-tuned ARM one of snes9x2002; the controls are already replayed
  from recorded runs. Neither is a clear win without a risky rewrite. Tried: `SNES_FAST_BLIT=1` (off by default,
  `CPPFLAGS=-DSNES_FAST_BLIT=1`) converts colours with three small tables instead of the shift and mask formula:
  identical for all 65536 colours (`tools/insncount/rgbtab_test.c`), blit 1.13M down to 0.90M instructions a frame,
  about 3% of the core's total. That is small, so there is no reason to turn it on unless the device shows a
  difference in the `blit` number.

