<h1 align="center">Arcade for iPod nano</h1>

<p align="center">
  <strong>Play your old console games on an iPod nano (7th generation).</strong><br>
  One app with one game library, from Game Boy all the way up to PlayStation and N64. Touch controls, tilt steering, portrait or landscape.
</p>

<p align="center">
  <a href="../../releases/latest"><img src="https://img.shields.io/badge/download-latest-e8a317" alt="Download the latest release"></a>
  <a href="https://github.com/nfzerox/NanoApps"><img src="https://img.shields.io/badge/needs-NanoApps-e8a317" alt="Needs NanoApps"></a>
</p>

<p align="center">
  <a href="#install">Install</a> ·
  <a href="#add-your-games">Add your games</a> ·
  <a href="#playing">Playing</a> ·
  <a href="#status">Status</a> ·
  <a href="docs/BUILDING.md">Build it yourself</a> ·
  <a href="#credits">Credits</a>
</p>

<p align="center">
  <img src="docs/assets/hero.jpg" alt="Arcade on five iPod nanos: the game library, Sonic on GBA and Genesis, the pause menu, and Crash Bandicoot on PS1" width="860">
</p>

## What is this?

Arcade turns an iPod nano 7th generation into a small handheld console. You open one app, pick a console, pick a game, and play. When you pick a game, Arcade loads the emulator for that console, so only one runs at a time.

- **Consoles:** PS1 · N64 · SNES · NES · GBA · GB/GBC · Genesis · Master System · Game Gear
- **Runs on:** iPod nano 7th generation, with [NanoApps](https://github.com/nfzerox/NanoApps) installed
- **Game files are not included.** You bring your own copies of games you own

It runs on NanoOS, a small custom OS for the nano that takes over the whole iPod while you play. Leave Arcade and you're back on the normal iPod software.

## Install

There are two apps. They install side by side and share the same games, so you can have both.

| | Arcade | Arcade Beta |
|---|---|---|
| Consoles | SNES, NES, GBA, GB, Genesis, SMS, GG | All of those, plus PS1 and N64 |
| For | Playing | Trying the newest work. PS1 and N64 are still slow |

1. Install [NanoApps](https://github.com/nfzerox/NanoApps#download-and-install-nanoapps) on your iPod, if you haven't yet
2. Download `arcade-<version>.zip` (or `arcade-beta-<version>.zip`) from the [Releases](../../releases/latest) page and unzip it
3. Put the iPod in disk mode so it shows up as a drive on your computer
4. Copy the `Apps` folder from the zip to the top of the iPod's drive. Merge it with the `Apps` folder that's already there
5. [Add your games](#add-your-games), then eject the iPod
6. Open **Arcade** on the iPod

To update, do the same again. Your settings and games stay.

## Add your games

Copy your games onto the iPod's drive, into the folder for each console. Create the folder if it isn't there.

| Console | Folder | How |
|---|---|---|
| N64 | `Data/N64` | Drop in `.z64`, `.v64` or `.n64` files |
| PS1 | `Data/PS1` | Drop in `.cue` files with their `.bin` files, or one folder per game |
| Master System | `Data/MasterSystem` | Drop in `.sms` files |
| Game Gear | `Data/GameGear` | Drop in `.gg` files |
| SNES | `Data/SNES` | `Games/00/cart.sfc`, `Games/01/cart.sfc` … (up to 12) |
| NES | `Data/NES` | `Games/00/cart.bin` … (up to 12) |
| GBA | `Data/Advance` | `Games/00/cart.bin` … (up to 8) |
| GB / GBC | `Data/GameBoy` | `Games/00/cart.bin` … (up to 32) |
| Genesis | `Data/Genesis` | `Games/00/cart.bin` … (up to 6) |

For N64, PS1, Master System and Game Gear, the file name is the name you see in Arcade. For the others, put each game in its own numbered folder. Arcade reads the name from the game itself. To pick your own names, add a `library.txt` next to the `Games` folder with one name per line, in folder order.

Use plain, unzipped game files. PS1 games need to be single-track BIN/CUE.

Here's what it looks like with a few games:

```
iPod/
└── Data/
    ├── N64/
    │   └── Mario Kart 64.z64
    ├── PS1/
    │   └── Crash Bandicoot/
    │       ├── Crash Bandicoot.cue
    │       └── Crash Bandicoot.bin
    └── Advance/
        ├── library.txt
        └── Games/
            ├── 00/cart.bin
            └── 01/cart.bin
```

## Playing

- **Touch controls** sit on top of the game. Each console gets its own pad: D-pad and A/B for Game Boy, the △ ○ × □ diamond and shoulder buttons for PS1, and so on
- **Hold it either way.** Landscape gives you the biggest picture. Portrait puts the game on top and the controls below it
- **The ☰ button** pauses the game. From there you can switch orientation, turn on tilt steering, show FPS stats, or exit the game
- **Tilt steering:** tilt the iPod to steer, for racing games. Turn it on in the ☰ menu
- **Home** takes you back to the game library

Arcade remembers your recent games and each game's settings.

## Status

| Console | Status | Speed |
|---|---|---|
| SNES | Playable | Up to 60 fps |
| NES | Playable | Up to 60 fps |
| GBA | Playable | Up to 60 fps |
| GB / GBC | Playable | Up to 60 fps |
| Genesis | Playable | Up to 60 fps |
| Master System | Playable | Up to 60 fps |
| Game Gear | Playable | Up to 60 fps |
| PS1 | Experimental, in Arcade Beta | 10–25 fps |
| N64 | Experimental, in Arcade Beta | 10–25 fps |

- No save states yet
- PS1 and N64 run, but most games are too slow to really play yet. They're getting faster with each beta
- Tested on a real iPod nano 7th generation

If something doesn't work, open an issue. Say which console and game, and whether you were in Arcade or Arcade Beta.

## Build it yourself

See [docs/BUILDING.md](docs/BUILDING.md). You need the ARM GCC toolchain, Python 3 and the NanoApps SDK. It also covers testing in the NanoEmu emulator without an iPod. Current development status, open issues and the active branch are in [docs/STATUS.md](docs/STATUS.md).

## Credits

Arcade stands on a lot of other people's work. Go give them a star.

- [NanoApps](https://github.com/nfzerox/NanoApps) by nfzerox, the homebrew app runtime for the nano. Arcade's launcher follows the chainloader from nfzerox's [iOS on iPod nano](https://github.com/nfzerox/iOSOniPodNano)
- [NanoOS](https://github.com/j-w-i/NanoOS), the kernel Arcade runs on, and its hardware documentation for the nano
- [NanoEmu](https://github.com/tenspav/NanoEmu), the iPod nano emulator used for testing

The emulators:

| Emulator | Used for | Licence |
|---|---|---|
| PCSX ReARMed, with the unai GPU and dynarec | PS1 | GPL-2.0 |
| Mupen64Plus (ARM new_dynarec) | N64 | GPL-2.0 |
| gles2n64 | N64 graphics on the iPod's GPU | GPL-2.0 |
| cxd4 | N64 RSP | CC0 |
| rokuyon | N64 software graphics | GPL-3.0 |
| Snes9x 2002 | SNES | Snes9x licence (non-commercial) |
| QuickNES | NES | LGPL-2.1 |
| gpSP | GBA | GPL-2.0-or-later |
| Peanut-GB | GB / GBC | MIT |
| PicoDrive | Genesis, Master System and Game Gear | MAME-style (non-commercial) |
| newlib, openlibm | C library and maths | BSD-style |

`THIRD_PARTY.txt` and the licence files in each emulator's source have the full notices. Several emulators are GPL, so anyone sharing a build has to share the matching source too. Snes9x and PicoDrive don't allow commercial use, so Arcade can only be shared for free.

This is an unofficial fan project. It isn't affiliated with or endorsed by Apple, Nintendo, Sony or Sega. All trademarks belong to their owners. Please only play games you own.
