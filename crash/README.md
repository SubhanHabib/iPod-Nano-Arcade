# Native Crash for iPod nano 7G

Native Crash is a standalone NanoApps app built from the 32-bit C1 engine at revision `ba5d657e76f1ea410ba92a9633c08950a3978d3e`. C1 runs Crash’s movement, collision, camera and original GOOL game scripts on the Nano’s ARM CPU. Its software renderer draws in color. The app ZIP contains the ARM program, manifest and icon. The importer reads the player’s PAL SCES-00344 BIN/CUE separately.

## Reproduce the simulator run

Run these commands from the prepared Mac workspace. They use the existing NanoApps SDK, ARM GNU toolchain, pinned C1 source, newlib, and Python environment with Unicorn, Pillow and pyelftools installed.

```sh
cd /Users/subs/Test/XTEINK
PY="$PWD/build/nano-genesis/arm-test-env/bin/python"
CRASH_DIR="/Users/subs/Downloads/G/PS1/Crash Bandicoot (Europe, Australia)"
CUE="$CRASH_DIR/Crash Bandicoot (Europe, Australia).cue"

"$PY" experiments/nano-arcade/crash/import-disc.py "$CUE" build/nano-c1/Data/Crash
make -C experiments/nano-arcade/crash -j8 PYTHON="$PY"
"$PY" experiments/nano-arcade/package.py crash
"$PY" experiments/nano-arcade/crash/verify.py
```

The importer verifies the complete BIN against SHA-256 `5ce711e16fdc01fe7796d0b9a56a3cf57ee1b89338784024f6a884ae847ff4c0`. It extracts the title/map, N. Sanity Beach, level-end tally and Jungle Rollers into 356 private files. Each 64 KiB page is loaded when C1 first needs it. The engine frees the level pages at transitions.

The test opens the ARM program inside the app ZIP. The ELF supplies symbol addresses for observation. The app boots from its own title screen. Its only game inputs are touch presses from the recorded route. The runner reads the composited framebuffer and the game’s position and level counters. The numbered route file contains button masks and durations only. Earlier PCSX pictures and the retail input route served as external references during development. The reproduction needs neither PCSX nor a saved game.

The test writes `build/nano-c1/verified/run.log`, the per-tick `trace.json`, `result.json`, the captured PNGs, and `Native-Crash.zip`. Each tick in the trace has the tick number, input mask, level ID, player presence, X, Y, Z, deaths, raw box counter (256 units per box), game state, map node, camera progress, live engine heap and peak engine heap.

## Verified route

| Game tick | Event |
| ---: | --- |
| 1 | Cold launch into the title/map scene |
| 569 | Entered N. Sanity Beach from map node 1 |
| 2,084 | The beach exit loaded the level-end scene |
| 2,494 | The game displayed “BUT YOU MISSED 38 BOXES” |
| 2,525 | Returned to the island map |
| 2,636 | Entered Jungle Rollers from map node 2 with a spawned player |
| 2,746–2,781 | Holding Up moved Crash from (2201344, 1041863, 32101632) to (2311936, 956378, 31380736) |

The simulator supplied seven 2 MiB heap blocks after loading the app. Peak tracked engine allocations were 6,075,136 bytes. Calling the resident’s unload callback released all tracked allocations. The simulated heap layout is an assumption. The previous physical Nano build submitted 175 changed Beach pictures in 16.739 seconds (10.45 FPS) and reached Jungle Rollers. The build with the updated renderer and PlayStation controller still needs physical timing.

The landscape controller shares Arcade’s PlayStation layout and touch targets. The D-pad moves Crash. Cross jumps and confirms menu choices, Square spins, and Start pauses during gameplay. Select and Start sit at the top center. Triangle, Circle, L1/L2 and R1/R2 send the corresponding original digital pad inputs. The build is silent and provides no persistent saves. The demonstrated route ends during Jungle Rollers. Later levels require additional imported assets and testing.
