"""Compare the packaged PS1 presenter's entire surface with game pixels and controller artwork."""
import argparse
import runpy
import struct
import sys
from array import array
from pathlib import Path

from PIL import Image

FRONTEND = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(FRONTEND))
launcher = runpy.run_path(str(FRONTEND / "check-arcade.py"))


def samples(out, source_size, dest_size):
    # Nearest-neighbour ties at a texel boundary can round either way on GL.
    numerator = (2 * out + 1) * source_size
    value, remainder = divmod(numerator, 2 * dest_size)
    return (value,) if remainder or not value else (value, value - 1)


def check_frame(machine, pixels, wide, out, source_width=320, source_height=240, stride=320, aspect=None):
    machine.wide = wide
    raw, width, height = machine.rgb()
    lcd = Image.frombytes("RGB", (width, height), raw)
    lcd.save(out)
    palette = struct.unpack("<16I", machine.u.mem_read(machine.syms["palette"], 64))
    overlay = machine.u.mem_read(machine.syms["plane"], 240 * 432 // 2)
    left, dw, dh = (machine.word(machine.syms[n]) for n in ("left", "width_out", "height_out"))
    aspect_width, aspect_height = aspect or (source_width,source_height)
    expected_width = min(width, height * aspect_width // aspect_height)
    expected_height = min(height, width * aspect_height // aspect_width)
    assert (left, dw, dh) == ((width - expected_width) // 2, expected_width, expected_height)
    source = array("H", pixels)
    nerr = 0
    examples = []
    for y in range(height):
        for x in range(width):
            pos = x * 240 + 239 - y if wide else y * 240 + x
            color = palette[(overlay[pos // 2] >> ((pos & 1) * 4)) & 15]
            alpha = color >> 24
            fg = (color >> 16 & 255, color >> 8 & 255, color & 255)
            if alpha == 255:
                expected = [fg]
            else:
                if left <= x < left + dw and y < dh:
                    candidates = (source[iy * stride + ix] for iy in samples(y, source_height, dh)
                                  for ix in samples(x - left, source_width, dw))
                else:
                    candidates = (0,)
                expected = []
                for p in candidates:
                    r, g, b = p >> 11, (p >> 5) & 63, p & 31
                    bg = ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))
                    expected.append(tuple((f * alpha + v * (255 - alpha) + 127) // 255
                                          for f, v in zip(fg, bg)))
            actual = lcd.getpixel((x, y))
            if all(max(abs(a - e) for a, e in zip(actual, candidate)) > 1 for candidate in expected):
                if len(examples) < 5:
                    examples.append((x, y, actual, expected))
                nerr += 1
    assert not nerr, (out, nerr, examples)
    print(f"{out.name}: all {width * height} pixels match", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("data", "pictures", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    disk = launcher["Disk"](args.data)
    for slot, name in enumerate(("crash", "harry")):
        machine = launcher["Arcade"](disk, largest_block=4 << 20,
                                     heap_blocks=[4 << 20, 2 << 20, 1 << 20, 512 << 10, 512 << 10])
        machine.choose("ps1")
        machine.select_game(slot)
        picture = (args.pictures / (name + ".rgb565")).read_bytes()
        assert len(picture) == 320 * 240 * 2
        ptr = machine.call(machine.module["retail_pixels"])
        # The core state stores guest RAM and video registers. The frontend owns
        # the previous picture separately, just as in the gameplay replay.
        state = (args.pictures / (name + ".state")).read_bytes()
        address, trampoline = 0x7000000, 0x7800000
        machine.u.mem_map(address, (len(state)+4095) & ~4095)
        machine.u.mem_write(address, state)
        machine.u.mem_map(trampoline, 4096)
        machine.u.mem_write(trampoline, bytes.fromhex("1847"))
        assert machine.call(trampoline, address, len(state), 0, machine.module["retro_unserialize"])
        machine.u.mem_write(ptr, picture)
        for wide in (True, False):
            if not wide:
                machine.ticks(1, (20, 120))
                machine.wide = False
            for _ in range(8):
                machine.ticks(1)
                machine.now += 3257
            assert bool(machine.u.mem_read(machine.module["wide"], 1)[0]) == wide
            assert machine.call(machine.module["retail_has_picture"])
            check_frame(machine, machine.u.mem_read(ptr,len(picture)), wide,
                        args.output / f"{name}-{'landscape' if wide else 'portrait'}.png")
        assert disk.get("/Data/PS1/graphics.txt") == b"OpenGL ES 1.1: RGBA tiles\n"
        machine.home()


if __name__ == "__main__":
    main()
