# PicoDrive core (second Genesis entry)

PicoDrive (notaz/picodrive, commit 26ecb2b6) built for the nano: Cyclone 68000 and DrZ80 in ARM
assembly, plus PicoDrive's ARM renderer, memory handlers and YM2612. It appears as
"Genesis (PicoDrive)" in Arcade, uses the same `/Data/Genesis` library, FPS overlay and 565
`game()` path in `arcade/video-gl.c`, and sends stereo sound to `nano_audio_samples`.

Build:

    picodrive/fetch-picodrive.sh          # clone into ../../.deps/nano-picodrive, generate Cyclone.s
    make -C picodrive PYTHON=$P           # nano-picodrive.a (ARM, -O2) + picodrive.hbapp
    $P package.py                         # NanoArcade.zip with five systems

`picodrive.mk` builds the core library inside the PicoDrive checkout. It points
`mkoffsets.sh` at the ARM `readelf`. Without that, every assembly offset becomes 0 and the
renderer writes to address 0.

Check in the simulator:

    $P picodrive/check-sonic.py "Sonic The Hedgehog (USA, Europe).md"

This reaches Green Hill on both Genesis cores and compares 120 updates of Right with idle,
starting from the same state. It also counts the instructions executed per 60 Hz update over
60 updates of the same scene.

Results (2026-12-06, simulator only; no GPU, driver or cache timing):

| Core | Right vs idle (pixels changed of 76,800) | Instructions per update |
|---|---|---|
| Gwenesis (Thumb, -O2) | 42,041 | 6.88 M |
| PicoDrive (ARM asm + ARM -O2 C) | 41,940 | 6.07 M |

The counts cover the whole frame callback: emulation, plus the standalone software 565→ARGB
present that both cores run in the simulator. They count instructions, not cycles. A Thumb
instruction and an ARM instruction cost about the same to issue on the Cortex-A8, but memory
stalls are not modelled.

Licences: PicoDrive is GPLv2 (`Licences/PicoDrive.txt`). Cyclone is GPLv2 or MAME
(`Licences/Cyclone*.txt`). DrZ80's header says "free for non-commercial use" (`Licences/DrZ80.txt`).
Building with the C Z80 core (`-U_USE_DRZ80`, add `cpu/cz80/cz80.c`) would avoid that term if
it matters.
