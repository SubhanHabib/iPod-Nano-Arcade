# Arcade for NanoOS

Arcade is a game launcher for the iPod nano (7th generation) running NanoOS, a custom OS for that iPod. It is one app with one game library. When you pick a game, Arcade loads the emulator core for that console:

PS1 · N64 · SNES · NES · GBA · GB · Genesis · SMS · GG

## Features

- **Game library.** Arcade scans the iPod's disk for games and lists them by console. It also keeps a list of recent games and per-game settings.
- **In-game ☰ menu.** Change the speed, switch between portrait and landscape, steer by tilting the iPod, and show FPS stats.
- **GPU drawing for PS1 and N64.** Both cores draw on the iPod's MBX GPU. PS1 picks the CPU or GPU renderer for each frame. N64 uses gles2n64 HLE graphics and can fall back to the rokuyon software RDP.
- **PS1 dynarec.** An ARM dynamic recompiler for the PS1 CPU (built with `DRC=1`).

## How the app is laid out on the iPod

```
Apps/
  NanoOS Arcade.nanoapp/     app id hb.nanoosarcade
    manifest.napp
    app.hbapp
    icon.bin
  Data/Arcade/
    kernel.bin               the Arcade kernel
    game.bin                 the front end (game library)
    settings.bin             settings and recent games (created by Arcade)
    PS1/game.bin             one core per console
    N64/game.bin
    SNES/game.bin
    NES/game.bin
    GBA/game.bin
    GameBoy/game.bin
    Genesis/game.bin
    MasterSystem/game.bin
    GameGear/game.bin
```

The Arcade kernel loads the front end. When you pick a game, the kernel runs that console's core, and when the game exits it loads the front end again.

## Adding games

Copy games onto the iPod's disk:

| Console | Where games go |
|---|---|
| N64 | `/Data/N64/*.z64` |
| PS1 | `/Data/PS1/<folder>/<game>.cue` (with its `.bin` files) |
| SNES | `/Data/SNES` |
| NES | `/Data/NES` |
| GBA | `/Data/Advance` |
| GB | `/Data/GameBoy` |
| Genesis | `/Data/Genesis` |
| SMS | `/Data/MasterSystem` |
| GG | `/Data/GameGear` |

For the cartridge consoles, Arcade reads the `Games/NN/cart.*` slots and the folder's optional `library.txt`. The scanner is in `.deps/arcade-nanoos/src/library.h`.

This repo has no games, BIOS files or disc images, and none can be included. Use only game images you own legally.

## Building

### 1. Toolchain

- `arm-none-eabi-gcc` (GCC 14 or newer; on macOS `brew install arm-none-eabi-gcc`), plus `make`, `python3`, `curl`, `zip`.
- The ARM newlib runtime and libstdc++ headers. They come from Debian packages and are not committed:

```sh
tools/fetch-deps.sh
```

### 2. Emulator libraries

The PS1, SNES and Genesis/SMS cores link a static library built from the emulator's source tree:

```sh
# PS1: PCSX ReARMed with the ari64 dynarec (see the header of drc.mk)
make -C .deps/nano-pcsx-drc -f "$PWD/.deps/ps1-gpu-nanoos/drc/drc.mk" TARGET=nano-pcsx.a
# Genesis: PicoDrive
make -C .deps/nano-picodrive -f "$PWD/experiments/nano-arcade/picodrive/picodrive.mk" nano-picodrive.a
```

`TARGET=` is needed on the command line: `Makefile.libretro` otherwise names the archive `pcsx_rearmed_libretro.so` and the PS1 link cannot find it. The SNES library (`nano-snes9x2002.a`) is built by its core's Makefile on first build.

### 3. Cores

```sh
build/build-arcade-cores.sh            # front end + GB, NES, SNES, GBA, Genesis, SMS, GG
cd .deps/ps1-gpu-nanoos   && make DRC=1 BUILD=build-arcade -j4
cd .deps/n64-mupen-nanoos && make BUILD=build-arcade -j4   # N64_GL=0: rokuyon soft-RDP only
```

Each build writes `<build dir>/game.bin`. `build/build-arcade-cores.sh stage` also copies the cores into `build/stage-arcade/Apps/Data/Arcade/`. Copy the PS1 and N64 cores there yourself.

### 4. Kernel and app bundle

```sh
make -C .deps/NanoOS KERNEL_DEFS=-DNANOOS_GAME_PROFILE   # build/kernel.bin -> Apps/Data/Arcade/kernel.bin (the flag turns on the game clock profile and SAFE check)
```

The app bundle (`manifest.napp`, `app.hbapp`, `icon.bin`) goes in `build/stage-arcade/Apps/NanoOS Arcade.nanoapp/`. `app.hbapp` is the NanoOS chainloader (`.deps/NanoOS/build/chainloader.hbapp`). `icon.bin` is made by `.deps/arcade-nanoos/tools/mkicon.py`. `manifest.napp` is made by `.deps/arcade-nanoos/tools/mkmanifest.py` (run it with the NanoApps tools' Python).

There are two apps that install side by side. Both read games from the same `/Data/<console>` folders.

| | Arcade (stable) | Arcade Beta |
|---|---|---|
| App id | hb.nanoosarcade | hb.nanoosarcadebeta |
| Bundle | `NanoOS Arcade.nanoapp` | `NanoOS Arcade Beta.nanoapp` |
| Data and settings | `Apps/Data/Arcade` | `Apps/Data/ArcadeBeta` |
| Consoles | 7 (no PS1, N64) | all 9 |
| Front end | `make frontend BUILD=build-lite EXTRA_CFLAGS=-DARCADE_HIDE_EXPERIMENTAL` | `make frontend BUILD=build-beta ARCADE_DATA=ArcadeBeta` |
| Launcher (`launcher/`) | `make BUILD=build-stable` | `make BUILD=build-beta ARCADE_DATA=ArcadeBeta ARCADE_NAME="Arcade Beta"` |
| Manifest | `mkmanifest.py <nanoapps> <bundle> nanoosarcade Arcade` | `mkmanifest.py <nanoapps> <bundle> nanoosarcadebeta "Arcade Beta"` |

The launcher makes the app's 32 KiB `settings.bin` on the first start. Stage the trees in `build/stage-stable` and `build/stage-beta`.

## Install on the iPod

1. Put the iPod in disk mode and mount it.
2. Copy `Apps/NanoOS Arcade.nanoapp/` and `Apps/Data/Arcade/` (the kernel, the front end and every core's `game.bin`) to the iPod. Use the staged tree in `build/stage-arcade/Apps/` or a release zip.
3. Put your games in `/Data/...` as shown in [Adding games](#adding-games).
4. Eject the iPod, then open Arcade from the NanoOS home screen.

## Downloadable build

```sh
tools/package-release.sh 1.0 stable   # -> dist/arcade-1.0.zip, from build/stage-stable
tools/package-release.sh 1.0 beta     # -> dist/arcade-beta-1.0.zip, from build/stage-beta
```

The script checks that every file in the staged `Apps/` tree is there, then zips only the app bundle, the kernel and the cores. It never includes settings, saves or games. To install, unzip and copy the `Apps` folder to the root of the iPod's disk, merging it with the folder that's already there. Then follow steps 3 and 4 above.

## Status and limits

| Console | Status | Speed |
|---|---|---|
| PS1 | Experimental | 10–25 fps |
| N64 | Experimental | 10–25 fps |
| SNES | Playable | Up to 60 fps |
| NES | Playable | Up to 60 fps |
| GBA | Playable | Up to 60 fps |
| GB | Playable | Up to 60 fps |
| Genesis | Playable | Up to 60 fps |
| SMS | Playable | Up to 60 fps |
| GG | Playable | Up to 60 fps |

- No save states and no in-game saves yet.
- `experiments/nano-arcade/` holds only the PicoDrive and PCSX port files the cores build from.

## Credits and licences

| Component | Used for | Licence |
|---|---|---|
| Mupen64Plus (ARM new_dynarec) | N64 core | GPL-2.0 |
| gles2n64 | N64 GPU graphics | GPL-2.0 |
| cxd4 | N64 RSP | CC0 |
| rokuyon | N64 software RDP | GPL-3.0 |
| PCSX ReARMed, with the unai GPU and dynarec | PS1 core | GPL-2.0 |
| Snes9x 2002 | SNES core | Snes9x licence (non-commercial) |
| QuickNES | NES core | LGPL-2.1 |
| gpSP | GBA core | GPL-2.0-or-later |
| Peanut-GB | GB core | MIT |
| PicoDrive | Genesis, SMS and GG cores | MAME-style (non-commercial) |
| newlib, openlibm | C library and maths | BSD-style |

`THIRD_PARTY.txt` and the licence files in each core's source tree have the full notices.

**GPL obligations.** Several cores are GPL, so any binary you share (a `game.bin` or a full install) has to come with the matching source code, or a written offer to provide it, under the same licence. That includes the NanoOS glue linked into the core. Keep the copyright notices. Some cores, such as Snes9x and PicoDrive, ban commercial use, so the whole bundle can only be shared non-commercially.
