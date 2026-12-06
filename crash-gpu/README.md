# Native Crash for Nano 7G

This development build uses the C1 reconstruction by wurlyfox and contributors, the NanoApps ARM runtime and OpenGL ES 1.1. On the Mac, the build reads the player's PAL SCES-00344 disc and compiles its distinct GOOL script instructions into ARM functions. The runtime selects those functions as objects advance through their original scripts. The CPU handles actor logic, collision, camera, geometry transforms and drawing order. The GPU shades and textures the triangles. This variant has no runtime dependency on PCSX.

The generated package contains game-specific compiled script logic and is for local testing with the player's copy. The game data for each imported area lives under Data/Crash. Arcade's general PS1 emulator remains separately available.

From the XTEINK project root, with the ARM toolchain and the Nano simulator Python environment already installed, run the following commands.

```sh
py="$PWD/build/nano-genesis/arm-test-env/bin/python"
"$py" experiments/nano-arcade/crash/import-disc.py "/path/to/Crash.cue" build/nano-c1-full/Data/Crash
make -C experiments/nano-arcade/crash-gpu -j4 all PYTHON="$py"
"$py" experiments/nano-arcade/crash-gpu/package.py
"$py" experiments/nano-arcade/crash/verify.py --gpu --artifacts build/nano-c1-full/compiled --data build/nano-c1-full/Data --output build/nano-c1-full/compiled-replay
"$py" experiments/nano-arcade/crash-gpu/level-smoke.py build/nano-c1-full/compiled build/nano-c1-full/Data/Crash build/nano-c1-full/level-checks
```

For an installation with limited free space, run the page packer after importing the disc. It compresses each 64 KiB page individually and checks the decompressed bytes against the original.

```sh
"$py" experiments/nano-arcade/crash-gpu/pack-pages.py build/nano-c1-full/Data/Crash build/nano-c1-full/packed/Data/Crash
```

Copy the packed level directories into `Data/Crash` on the Nano. Existing original pages can stay in place. The app reads an original page directly when present and inflates the corresponding `.z` file when needed. To replay this layout in the simulator, pass the packed `Data` path to `verify.py --data`.

The replay cold-launches the package, drives the PlayStation touch controls through N. Sanity Beach and the box tally, and checks movement and pause in Jungle Rollers. It records pictures from the host GL driver. The separate area check sets the engine's destination directly and exercises the first 60 updates of each area. A complete campaign playthrough and physical Nano timing for the GPU build are outstanding. The Cave data uses an older directory layout and hits an incompatible script address at startup. Sound output and persistent game saves remain outstanding in this standalone build.
