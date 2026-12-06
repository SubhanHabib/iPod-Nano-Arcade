"""Reach Green Hill on the GBA cartridge via touch, then compare Right with idle from one state."""

import sys
import struct
from pathlib import Path
from PIL import Image, ImageDraw
from check import Machine, ROOT, BASE, FB, SHARED, HEAP

rom = Path(sys.argv[1]).read_bytes()
m = Machine("advance", {"/Data/Advance/Game.gba": rom})
for t in range(1370):
    points = [(248, 18)] if t % 110 in (70, 71) else [(407, 192)] if t % 110 in (90, 91) else []
    m.ticks(1, *points)
# Let any Start press from the title-entry script clear. Use an identical state for both branches.
m.ticks(400)
ctx = m.u.context_save()
saved_now = m.now
areas = [
    (BASE, len_) for begin, end, _ in m.u.mem_regions() if begin == BASE for len_ in (end - begin + 1,)
]
areas += [(SHARED, 0x40000), (FB, 0x66000), (HEAP, len(rom) + 4)]
snapshot = [(a, bytes(m.u.mem_read(a, n))) for a, n in areas]


def game_image():
    addr = m.syms["_ZL6screen"]
    frame = bytes(m.u.mem_read(addr, 256 * 160 * 2))
    rgb = bytearray()
    for y in range(160):
        for (v,) in struct.iter_unpack("<H", frame[y * 512 : y * 512 + 480]):
            r, g, b = v >> 11, (v >> 5) & 63, v & 31
            rgb.extend((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
    return Image.frombytes("RGB", (240, 160), bytes(rgb))


before = game_image()
m.ticks(75)
idle = game_image()
for addr, data in snapshot:
    m.u.mem_write(addr, data)
m.u.context_restore(ctx)
m.now = saved_now
m.ticks(75, (71, 196))
right = game_image()


def different(a, b):
    return sum(x != y for x, y in zip(a.get_flattened_data(), b.get_flattened_data()))


changed = different(idle, right)
sheet = Image.new("RGB", (3 * 240, 183), "#19242e")
draw = ImageDraw.Draw(sheet)
for n, (img, title) in enumerate(
    [(before, "Start"), (idle, "Idle for 75 updates"), (right, "Right for 75 updates")]
):
    sheet.paste(img, (n * 240, 0))
    draw.text((n * 240 + 7, 165), title, fill="white")
sheet.save(ROOT / "build" / "green-hill-gba.png")
m.ppm("green-hill-gba-landscape")
print(f"75 updates from a shared state. Idle vs Right changed {changed:,} of 38,400 game pixels.")
assert changed > 4000
m.turn()
m.ppm("green-hill-gba-portrait")
preview = Image.new("RGB", (704, 470), "#101a22")
pen = ImageDraw.Draw(preview)
for orientation, x in (("landscape", 8), ("portrait", 456)):
    with Image.open(ROOT / "build" / f"green-hill-gba-{orientation}.ppm") as image:
        preview.paste(image, (x, 30))
    pen.text((x, 8), orientation.capitalize(), fill="white")
preview.save(ROOT / "build" / "nano-layouts.png")
