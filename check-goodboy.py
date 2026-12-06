"""Replay the Xteink GBA route through NanoApps touch and compare the game raster."""

from pathlib import Path
import sys
from check import Machine, ROOT

rom = Path(sys.argv[1])
reference = Path(sys.argv[2])
m = Machine("advance", {"/Data/Advance/Game.gba": rom.read_bytes()}, largest_block=4 << 20)
for f in range(1140):
    start = 98 <= f < 104
    right = 164 <= f < 209 or 369 <= f < 780
    a = (
        213 <= f < 237
        or (261 <= f < 369 and (f - 261) % 9 < 3)
        or (420 <= f < 780 and (f - 420) % 60 < 8)
    )
    left = False
    if f >= 780:
        phase = (f - 780) % 160
        left = phase < 80
        right = not left
        a = phase % 80 < 10
    pts = []
    if right:
        pts.append((71, 196))
    if left:
        pts.append((15, 196))
    if a:
        pts.append((407, 192))
    if start:
        pts.append((248, 18))
    m.ticks(1, *pts)
    if f in (97, 779, 859, 1139):
        frame = m.u.mem_read(m.syms["_ZL6screen"], 256 * 160 * 2)
        other = (reference / f"frame-{f}.rgb").read_bytes()

        # The original core uses 256 pixels of storage per 240-pixel scanline.
        def visible(data):
            return b"".join(data[y * 512 : y * 512 + 480] for y in range(160))

        assert visible(frame) == visible(other), f"Game framebuffer differs at update {f}"
        print(f"Update {f}: all 38,400 RGB565 game pixels match the X4 Pro reference.", flush=True)
        if f == 859:
            m.ppm("goodboy-gameplay")
