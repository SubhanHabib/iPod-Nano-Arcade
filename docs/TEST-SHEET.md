# Test sheet: PS1 and N64 speed and fixes (2026-12-25)

Four core builds, made from commit `c0395f6`, are in `build/test-builds/` on the Mac (not in git; checksums in
`SHA1S.txt`). Each is one file. To try one, put it on the iPod in place of the same core, keeping the old file as
`.prev-<time>` and comparing with `cmp` after copying (the usual rule; `tools/deploy.sh` does this for a whole app):

- PS1 builds replace `/Apps/Data/ArcadeBeta/PS1/game.bin`
- N64 builds replace `/Apps/Data/ArcadeBeta/N64/game.bin`

Turn "Debug info" on in the game menu for the numbers below, and read the exit page after quitting. Debug off is the
normal state, so turn it off again afterwards.

| Build | What differs from the installed build | Game | What to do and read |
|---|---|---|---|
| PS1-A-base | Only the extra logging: GPU state in the stall log, debug.log result on the exit page | Gran Turismo | Start a race. Read the exit page lines `gpu status ...` (blank, prims, draws, lit) and `log oA sB wC`, and say whether the race ever appears. The `cd id ... hacks strict 1 gte 1` line in the Debug report should show for Gran Turismo (both safeguards on). |
| PS1-A-base | same | Crash Bandicoot | Play 30 s of the first level. Read `gpu auto N% ...` on the exit page (N should not be 0 in a 3D scene) and the `emu ms` and `G` numbers on the overlay. This is the speed to beat. |
| PS1-B-speed | A plus two switches turned on: a faster polygon divide (UNAI renderer only) and a faster picture copy | Crash Bandicoot | Same 30 s, same level, same place. Read the same `emu ms` and `G`. Faster means a lower `emu ms` or a higher `G`. To force the renderer this build changes, make `/Data/PS1/renderer.txt` contain `cpu` for one run, then delete it for the normal `auto` run. Look at the picture too: it should look exactly the same as A. |
| PS1-B-speed | same | Gran Turismo | Same as above for speed (menus and the race if it shows). |
| N64-A-base | Nothing (same as installed) | Mario Kart 64 | Race 30 s. Read `G` (was 18-21) and `cpu`. |
| N64-B-homepoll | Home button is also read every 8 ms inside the emulation slice | Mario Kart 64 | Race 30 s, same place: `G` should be the same as A. Then tap Home briefly, 20 times, and say how many were missed (A can miss a short press). |

A fifth build, for the Game Boy Advance core (it goes in `/Apps/Data/Arcade/gba/game.bin`, same folder as the
installed GBA core, not into ArcadeBeta):

| Build | What changed | Game | What to do |
|---|---|---|---|
| GBA-A-base | Nothing (same as installed, with saves) | Any GBA game with a lot of scrolling | Play 30 s. Read `emu` and `blit` on the speed page after quitting. |
| GBA-B-fastblit | The 240x160 picture is converted to the iPod's screen with about a quarter of the work | Same game, same place | Same 30 s. `blit` should drop clearly and the picture must look exactly the same; if it does not, leave it off. |

What each one would tell us:


- **GT:** Gran Turismo is already on the exact-GTE and strict-SMC lists, so there is no separate build to try; the
  stall log shows whether the hacks really were off for it. If the race stays black with `prims 0`, the game never
  draws; `blank 1`, it draws but hides the picture; `lit` high but black, the picture is lost after drawing.
- **PS1-B:** the instruction counts say about 7% fewer instructions for the polygon drawing in the UNAI renderer and
  about 900,000 fewer instructions a frame in the picture copy. Whether that is visible in fps on the device is
  exactly what the test measures. If nothing changes in `G`, nothing is lost: leave it off.
- **N64-B:** only about the Home press; speed should not change.
- **GBA-B:** the instruction counts say about 35% fewer instructions per frame in a busy scene, so this is the one
  most likely to be visible. The picture is identical on the host for every pixel.

Two cautions: these builds have not run on the device (they ran in NanoEmu with the output unchanged). Install
them on top of the front end already on the iPod; do not mix with an older one.

## Saves, and back up first

All four builds include the in-game saves work (commit 695631f is earlier than the builds, and it covers every
console). That work has **never run on a real iPod**; it only ran in NanoEmu. So:

1. **Back up the iPod's `Data` folder before installing** (copy it to the Mac; do not delete anything on the iPod).
2. Test saves first with a Game Boy game: save in the game, quit to the menu, start it again, and check the save is
   there. Then one game on each console you care about.
3. If anything about saves looks wrong, copy `Data/ArcadeSaves.bin` and the files next to the games off the iPod before
   trying again, so the problem can be looked at.

