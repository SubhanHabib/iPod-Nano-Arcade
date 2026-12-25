# Building Arcade

For developers. Most people should use the [download](../README.md#install) instead.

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
3. Put your games in `/Data/...` as shown in [Adding games](../README.md#add-your-games).
4. Eject the iPod, then open Arcade from the NanoOS home screen.

## Downloadable build

```sh
tools/package-release.sh 1.0 stable   # -> dist/arcade-1.0.zip, from build/stage-stable
tools/package-release.sh 1.0 beta     # -> dist/arcade-beta-1.0.zip, from build/stage-beta
```

The script checks that every file in the staged `Apps/` tree is there, then zips only the app bundle, the kernel and the cores. It never includes settings, saves or games. To install, unzip and copy the `Apps` folder to the root of the iPod's disk, merging it with the folder that's already there. Then follow steps 3 and 4 above.

## Testing in NanoEmu

`tools/emu-run.sh` runs either app in NanoEmu, the nano 7G emulator in `../arcade-incoming/emulator`. It needs no iPod snapshot and no disk image. It starts NanoOS bare-metal: an emulator build of the kernel is loaded at `0x08000000`, with a stub boot ROM. Every file the kernel, front end and cores open comes from a table in RAM at `0x0c000000` (`-M nano7,extra-dram=2`). `tools/emu-files.py` builds that table from a folder laid out like the iPod's disk. It also builds the launcher's handoff block, so the kernel starts with the splash and goes straight into the front end.

```sh
tools/emu-run.sh stable --build --selftest --window    # build the emulator variants, then show the screen in a window
tools/emu-run.sh beta --games ~/nano-games              # a folder laid out like /Data (GameBoy/Games/00/cart.bin, ...)
tools/emu-run.sh stable --selftest --script taps.txt --steps "w:9 s:game w:3 k:h w:3 s:back q"
```

- `--build` builds the emulator variants of the kernel (in `build/emu-<mode>/kernel-src`, so `.deps/NanoOS/build` is not touched), the front end (`build-emu-lite` / `build-emu-beta`) and the classic cores (`build-emu-arcade`). PS1 and N64 are added for beta only if their `build-emu-arcade/game.bin` exist.
- `--selftest` adds a generated 32 KiB Game Boy cartridge called "EMUTEST" (it loops forever and contains no game data), so you can test a launch without games.
- `--menu-test` uses a Game Boy core that opens the pause menu after 6 s and taps through its rows in both orientations. It draws the hit areas while doing so.
- Without `--window`, the run is headless. Screenshots go to `build/emu-<mode>/shots/` (`tools/emu-drive.py` steps: `w:SEC`, `s:NAME`, `k:h` for Home, `q`).

Limits:
- Touch: NanoOS booted without RetailOS does not set up the touch controller, so mouse and QMP touches never reach the app. Script the front end's taps instead. Each line of `--script FILE` (copied to `emu-script.txt`) is `seq ms x y hold_ms [dy]` in portrait pixels: `seq` 1 is the first front end run, 3 the run after the first game returns. Example: `1 4000 60 235 150` opens the GB card, then `1 5500 120 100 150` starts its first game.
- Home: Home in a game goes back to the library. Home in the front end restarts the emulated iPod (that is "leave the app"). NanoEmu then reloads its boot state, so settings changed during the run are lost.
- Saves: games save into `/Data/ArcadeSaves.bin` in the RAM table, so they last until the emulator quits. The iPod's flash writes and the launcher's copy to ordinary files are not part of this; they have their own tests (below).
- QEMU: `build/qemu-system-arm` in the emulator folder needs Homebrew's capstone. The copy inside `dist/NanoEmu.app` brings its own libraries and is the default (`--qemu PATH` to change).
- RetailOS route: with the snap6 snapshot (`~/Library/Application Support/NanoEmu/snapshot`), NanoEmu boots RetailOS. The real launcher, though, needs an app slot and reads the kernel and cores through RetailOS from the disk image (`ipod-disk.dd`, `nand-disk=`), which is not part of the snapshot. Until that image exists, use the bare-metal route above.

## Testing saves

```sh
tools/savetest/build.sh                  # NanoEmu kernel and cores (needs the PS1 and N64 libraries from step 2)
tools/savetest/run.py                    # every console and save type, in NanoEmu
tools/savetest/run.py -j 1 snes          # one case
launcher/tests/test_saves.sh             # the launcher's copy to ordinary files, with power cuts
cd .deps/NanoOS/runtime/storage          # the flash write, on a model of the flash
cc -std=gnu11 -g -fsanitize=address,undefined -I. -I../../sdk/src/storage test_write_page.c \
  ../../sdk/src/storage/{game,save}.c {sftl,disk,mount,handoff,hfs,fat,partition,write,reclaim,append,collect}.c -o /tmp/twp && /tmp/twp
```

`run.py` makes its own small cartridges (`carts.py`; no game data). Each adds one to a count in its save, once from nothing and once from a save file as another emulator writes it. The run waits for the save, presses Home, starts the game again and checks that the count goes on.
