# Nano Arcade for iPod nano (7th generation)

Unzip **NanoArcade.zip** and copy **Apps/Arcade.nanoapp** into **Apps** on a NanoApps-enabled iPod. Open **Arcade** on the home screen, tap a system, then tap a game. Only the selected emulator loads into memory. Each system includes an example for use without a library. On an upgrade, move the former Genesis, Pocket, Advance and PS1 Lab app folders out of **Apps** to retire their separate icons. Keep the existing **Data** folder for games and saves. This build targets the NanoApps resident ABI 2. The iOS or Android guest can stay closed.

Arcade uses the NanoApps OpenGL ES 1.1 surface for Genesis, Game Boy, Game Boy Color, Game Boy Advance and PlayStation. The GPU scales and rotates the game texture and blends the controls over it. The console cores generate their native pixels on the CPU, including PlayStation polygon drawing. The GL presenter uploads the current game picture and only the controller tiles that change. Game Boy Advance and PlayStation use power-of-two RGBA tiles with padded edges. The other systems try one texture at the game’s native size and fall back to power-of-two strips when required. The active upload mode is recorded in each system’s `Data` folder as `graphics.txt`. The separate development apps use the original framebuffer path for comparisons.


| App | Included | Your cartridge on the iPod disk |
| --- | --- | --- |
| Genesis | Gwenesis with homebrew Pong | `/Data/Genesis/Game.md` |
| Pocket | Game Boy and Game Boy Color with Five Lights Color | `/Data/Pocket/Game.gb` or `/Data/Pocket/Game.gbc` |
| Advance | Game Boy Advance with the InkPad A-button test | `/Data/Advance/Game.gba` |
| PS1 Lab | Animated triangle demo, or a prepared PlayStation disc | `/Data/PS1/disc.idx` and its numbered `.bin` files |

Use uncompressed game files. Create the folders in the table or copy the directories from **Data** in the ZIP. Each app can open a library of games or use the single-game paths above. For those paths, Pocket checks Game.gbc first. Genesis accepts up to 4 MiB, Pocket up to 8 MiB and Advance up to 32 MiB. Actual cartridge capacity depends on available contiguous NanoApps memory. Advance reads the physical cartridge bytes into RAM in chunks and emulates the padding for its mirrored address range. PS1 Lab keeps PlayStation sound RAM and guarded video RAM in the loaded app image, requests a separate 2 MiB block for the PlayStation's main RAM, and allocates smaller buffers individually. The resident releases the extra buffers on app exit. The triangle demo requests a single 2 MiB block. PS1 Lab records boot memory in `/Data/PS1/memory.txt` and startup milestones in `/Data/PS1/progress.txt`. The progress log records the last stage, elapsed milliseconds, completed updates, frames delivered by the core, surface redraws and peak private stack use. The app displays “Starting disc...” until the game supplies a non-black picture.

PS1 measures new game frames submitted to the Nano screen over ten-second intervals. After playing, exit with Home. For a library disc, its latest completed interval is in **Data/PS1/Games/NN/fps.txt**. A single-disc setup writes **Data/PS1/fps.txt**. The value excludes redraws caused solely by the controls.

## Optional native PS1 blocks on Nano 7

The base Arcade ZIP contains the emulator and importer. The optional packs are generated on a Mac from the player's own single-track BIN/CUE. The tested editions are European Crash Bandicoot (SCES-00344) and the European English/Dutch/Danish Harry Potter and the Philosopher's Stone (SLES-03665). The generated 32-bit ARM code targets NanoApps Arcade on Nano 7.

Add any supported single-track MODE2/2352 BIN/CUE to the installed Arcade library with Python 3 on the Mac. Arcade runs unprofiled games through PCSX-ReARMed with the same PlayStation controls and per-disc memory card. Exact editions with an optional optimization profile also use Arm GNU GCC 16.2.0 and its binutils to build the pack.

```sh
python3 Native/compile-disc.py "/path/to/Crash.cue" "/Volumes/YOUR_NANO/Data/PS1" --library
```

Run the same command with Harry Potter's CUE whenever you want to add it. The importer finds the existing disc by its index or appends the new disc in the next numbered game folder. For a matching profile, it creates `native.hbapp` in that game's folder. Eject, unplug, and reopen the game from Arcade. Removing only that file restores ordinary emulation for the game. The console OS, Arcade application, other library entries and save files require no changes. In a source checkout the importer is `ps1/native/compile-disc.py`. Compiler output must match the digest accepted by this Arcade version.

## Choose a game

Run the included preparer on your computer, pointing it at your game collection and a new staging directory.

```sh
python3 prepare-library.py "/path/to/my/games" "./nano-library/Data"
```

Copy the system folders from that staged **Data** directory into **Data** on the Nano. Arcade reads the selected system’s library. Tap a title to play. **Next** and **Previous** page through longer lists. Tap **< Systems** in the game list to switch systems. During play, press Home and reopen **Arcade** to choose again. Each disc or cartridge keeps its existing save identity. The preparer accepts uncompressed cartridges, zipped cartridges, and single-track PS1 CUE/BIN pairs. The table above also works for a single game.

**Game Boy Advance** uses gpSP's ARM recompiler. After using the game's save feature, the disk icon or Home writes the cartridge memory to the same two save slots as 44VBA. Reopen that title and use its Continue or Load option. Large cartridges use the ROM page cache when a single RAM allocation cannot fit the game.

**Goodboy FPS test** on the Arcade system picker runs 44VBA, the gpSP interpreter, and finally the gpSP recompiler. Place Goodboy Advance at `/Data/Advance/Game.gba` for this test. Both cores play the same route with scripted controls. After warm-up, each times 360 game pictures submitted through Arcade's normal display path. Three checks on the game picture identify the route. Arcade saves each result before loading the next core, so a later crash preserves completed measurements. An FPS result labelled **Int** belongs to that interpreter. Dashes mean that the corresponding core did not reproduce the route. Arcade writes the counts, elapsed microseconds and image checks to `/Data/Advance/goodboy-fps.bin`.

## Audio

The four cores produce PCM game audio. The app simulator can play it through the Mac's audio output and record it as a WAV. Continuous headphone output on the stock NanoApps resident still needs a streaming backend. The installed SDK provides a single-shot WAV player.

## Play and save

Landscape opens with the Home button on the right. Tap the rotate arrow to switch orientation during play. Landscape centres the game and lets the controller overlap its edges. Portrait places the game at the top and the D-pad and face buttons underneath. Start and Select stay at the top center. At the full 240 × 432 surface, the landscape and portrait game sizes are 320 × 240 and 240 × 180 for Genesis, 266 × 240 and 240 × 216 for GB/GBC, and 360 × 240 and 240 × 160 for GBA. The invisible touch area extends up to 20 pixels beyond each drawn button. A tap directly on a visible button takes priority in a crowded part of the controller. A second finger can hold an action button while steering diagonally. Pocket and Advance have A, B, Start and Select. Advance adds L and R.

Five Lights starts in play. Move the cursor and tap A to toggle a lamp and its neighbours. Try to light all five. In InkPad, hold A to darken the upper part of the screen and release it to turn it white again. The PS1 demo animates automatically. With a disc loaded, PS1 Lab shows the standard PlayStation digital pad in either orientation. The D-pad is on the left. The face buttons form a diamond on the right, with △ at the top, ○ on the right, × at the bottom and □ on the left. L1/L2 and R1/R2 are separate shoulder buttons. SELECT and START sit next to each other at the top center in both orientations. Each is 19 pixels high and accepts touches across 37 vertical pixels. The D-pad and face buttons sit five pixels from the lower corners. The rotate arrow sits in the left margin in landscape and in the center of the controller area below the game in portrait. In Crash, press START at the title and × to enter N. Sanity Beach from the map. The D-pad moves Crash, × jumps and □ spins. Tap the rotate-arrow icon to switch orientations. Genesis has a single centered START button. Pocket uses the Game Boy A/B layout and Advance adds L/R at the upper corners. The floppy-disk icon for cartridge saves sits in the right margin in landscape or under the game in portrait. Genesis automatically saves cartridge RAM for games such as Sonic 3 in `/Data/NanoArcade` and restores it on launch. Each cartridge gets two alternating, checksummed save files.

In Pocket and Advance, use the game's own save command if it has one, then tap the floppy-disk icon to copy its cartridge save to the Nano. A check mark confirms the write. A cross means it failed. On the next launch, use the game's usual Continue or Load command. Each ROM has its own pair of checksummed files under `/Data/NanoArcade/`, so a truncated write can fall back to the previous save. Genesis automatically writes supported cartridge saves during play and on app exit. Pocket currently supports ROM, MBC1, MBC2, MBC3 without clock and MBC5 without rumble, matching the reader adapter.

## What ran off-device

The test harness relocates the ARM code from the distributable ZIP into an ARM instruction simulator. The emulator cores, colour conversion, control layout and button hit testing execute inside that image. The harness supplies a simulated disk, allocator, clock and touch stream. Its frame counts measure guest progress. Two physical Nano Green Hill samples averaged 58.85 and 59.78 game updates per second, with 20.20 and 24.56 pictures submitted per second respectively. Each sample lasted roughly four seconds. The LCD’s actual presentation rate and input latency still require a separate measurement.

* Genesis uses the packaged build from the [Green Hill replay](../nano-genesis/README.md).
* Pocket runs both editions of Five Lights, checks the colour-only cartridge's red/green palette, changes the board with simultaneous Right and A, writes a battery save and restores the board and cursor in a fresh app instance.
* Advance runs InkPad with held/released A. A separate SRAM cartridge survived two cold launches and recovered the older intact save after a simulated interrupted write. Goodboy Advance plays the reader's scripted route with touch input. All 38,400 game pixels match the saved X4 Pro simulation at updates 97, 779, 859 and 1139. All six supplied GBA titles reached gameplay. Both Need for Speed titles reached a race, The Simpsons reached a drive in Springfield, and Sonic reached Green Hill Act 1. From identical state, 75 updates holding Right changed 19,760 of 38,400 pixels compared with leaving Sonic idle. Per-game log files and images are kept in the local build folder.
* PS1 Lab boots the PAL Crash Bandicoot disc (SCES-00344) with PCSX-ReARMed's built-in BIOS services and streams sectors from the NanoApps disk. The packaged ARM emulator completed N. Sanity Beach and loaded Jungle Rollers using recorded controller inputs. During 150 updates of active play, it redrew the app surface 77 times and produced the same displayed picture on all 150 callbacks as the full-redraw build. Harry Potter and the Philosopher’s Stone cold-loaded a 6% game save and resumed in the Gryffindor common room. Press × on the first book to continue. Near Dumbledore, □ activates the “Talk To” prompt. The independent triangle demo still uses PSXE and runs with no disc present.

## Prepare a PlayStation disc

The included `prepare-disc.py` takes a CUE file and its matching raw BIN. This version supports one MODE2/2352 data track starting at index 00:00:00. Keep the CUE and BIN together and choose a new output folder.

```sh
python3 prepare-disc.py "/path/to/Crash Bandicoot (Europe, Australia).cue" ./prepared/PS1
```

In a source checkout the script is at `ps1/prepare-disc.py`. Copy the resulting **PS1** folder into **Data** on the Nano. Keep `disc.idx` and all the numbered files together. Open **PS1 Lab**. Removing the folder restores the built-in triangle demo. The app verifies the disc pages and keeps 32 raw sectors in the read cache. Smaller reads from the same page use checksums captured when the whole page was verified. The built-in BIOS implementation runs this disc without a Sony BIOS file. Slot 1 provides a 128 KiB memory card for each prepared disc. Use the game’s save command. PS1 Lab writes changed card data to two alternating, checksummed files under `/Data/NanoArcade/` and flushes pending writes when the app exits. Slot 2 is empty.

## Reproduce

The project uses the adjacent NanoApps SDK and ARM header checkout used by the Genesis app. Set `NANO_SDK` and `ARM_HEADERS` to override them. The SDK Python environment supplies pyelftools and the icon packager's dependencies. Install ARM GNU GCC/G++, make and LLVM (set `LLVM_BIN` for the MIPS assembler and objcopy). The build uses these source revisions in the XTEINK workspace.

| Dependency | Revision | Expected directory |
| --- | --- | --- |
| NanoApps | `317806b4b7c3d84d3eecb33323475313aa14e08b` | `../iPodNanoAndroid/.cache/nanoapps` from the workspace root |
| [Walnut-CGB](https://github.com/Mr-PauI/Walnut-CGB) | `a42c186917516cc9c80515ceae1121600a071628` | `.deps/walnut-cgb` |
| [gpSP](https://github.com/libretro/gpsp) | ARM recompiler at `5819380c2ffb0900219d700a382ee68c464ebb99` | `experiments/nano-arcade/gpsp` |
| [44VBA](https://github.com/44670/44vba) | Local reader adaptation of `e98726a90afd52fb52c0b760eea3783785064c93` | `experiments/gba/44vba` |
| [PCSX-ReARMed](https://github.com/notaz/pcsx_rearmed) | `d6be29dbaf237327ddcc00fb20def311029e0504` | `.deps/nano-pcsx` |
| [PSXE](https://github.com/allkern/psxe) | `8459c63ed78c703f46e3c51daa65a2fdf96d02e6` | `.deps/nano-psxe` |
| [OpenLibm](https://github.com/JuliaMath/openlibm) | `5fe399749f9276eaa0b8403e507470da05cbbb3f` | `.deps/nano-openlibm` |

From this directory, with the Genesis package built:

```sh
make -C pocket PYTHON="$SDK_PYTHON"
make -C advance PYTHON="$SDK_PYTHON"
sh ps1/retail/setup.sh
make -C ps1 PYTHON="$SDK_PYTHON"
"$SDK_PYTHON" package.py
```

Use a Python environment with Unicorn and pyelftools for the following commands. The Sonic screenshot check also uses Pillow.

```sh
python check.py pocket
python check.py pocket ../../examples/five-lights/FiveLights.gb
python check.py advance
python check-sram.py
python check.py ps1
python check.py game "/path/to/game.gba" --frames 500
python check-goodboy.py "/path/to/Goodboy.gba" ../../build/goodboy-ab/verify-44vba
python check-sonic.py "/path/to/Sonic The Hedgehog - Genesis (USA).gba"
python ps1/prepare-disc.py "/path/to/Crash Bandicoot (Europe, Australia).cue" ./prepared/PS1
python ps1/check-retail.py ./prepared/PS1 ./crash-results
python ps1/check-retail.py ./prepared/PS1 ./crash-results --check-slices
```

On macOS, `check-arcade.py /path/to/prepared/Data /path/to/results` opens the games from the packaged icon. The test runs the Nano ARM code and sends its OpenGL calls to a host GPU. In `ps1/benchmark-scene.py`, pass the route, disc CUE, portable PCSX state, initial 320 × 240 RGB565 frame, reference hash file and output JSON. Choose `--updates 250` for correctness or `--seconds 25` for a stopwatch measurement. Adding `--arcade-data /path/to/prepared/Data` tests the unified GL app. Physical GPU speed and driver memory use require a Nano run.

The retail test starts at disc boot, taps through the title and map, then compares idle, Right and Cross from the same point on the beach. It writes the player coordinates, controller comparison and a two-second gameplay GIF to the output directory. The GIF uses the simulated PAL clock. The emulator reports image changes separately from the simulated 50 Hz refresh. The older `ps1/check-crash.py` exercises the isolated PSXE CPU demo and records its first missing BIOS call. External cartridges, disc data and Sony BIOS images are excluded from the distribution.
