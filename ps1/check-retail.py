"""Boot the packed NanoApp against prepared disc pages using only NanoApps SDK service mocks."""

import argparse
import json
import struct
import sys
import time
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check import BASE, FB, HEAP, SHARED, Machine


class DiscFiles:
    def __init__(self, folder):
        self.folder = folder
        self.reads = []
        self.saves = {}

    def path(self, name):
        if not name.startswith("/Data/PS1/"):
            return None
        leaf = name[len("/Data/PS1/") :]
        return self.folder / leaf if "/" not in leaf and leaf not in ("", ".", "..") else None

    def __setitem__(self, name, value):
        if name.startswith("/Data/NanoArcade/") and name.endswith(".sav"):
            self.saves[name] = value
            return
        # Diagnostic writes are private to the simulator instance.
        if name not in ("/Data/PS1/memory-error.txt", "/Data/PS1/memory.txt", "/Data/PS1/progress.txt"):
            raise ValueError(name)
        self.last_diagnostic = value

    def __contains__(self, name):
        if name in self.saves:
            return True
        p = self.path(name)
        return p is not None and p.is_file()

    def get(self, name, default):
        if name in self.saves:
            return self.saves[name]
        p = self.path(name)
        if p is None or not p.is_file():
            return default
        if name.endswith(".bin"):
            self.reads.append(p.name)
        return p.read_bytes()


def frame_image(m):
    pixels, width, height = m.rgb()
    return Image.frombytes("RGB", (width, height), pixels)


START, CROSS, RIGHT, UP = 128, 32, 8, 1
LEVEL_FRAME = 2650


def touch(m, keys=0):
    pts = []
    for bit, xy in [
        (START, (248, 18)),
        (CROSS, (378, 216)),
        (RIGHT, (71, 196)),
        (UP, (43, 168)),
        (16, (348, 186)),
    ]:
        if keys & bit:
            pts.append(xy)
    m.ticks(1, *pts)
    m.now += 20000 - 16743


def route(f):
    if 450 < f <= 1980:
        if f % 140 in (60, 61, 62):
            return START
        if f % 140 in (100, 101, 102):
            return CROSS
    return 0


def find_crash_position(machine):
    # Find ptrs.psxM in the pinned core's register block by verifying the player
    # object's two self-references at their exact addresses within PS1 main RAM.
    guest_address = 0x8009E0B4
    link = struct.pack("<I", guest_address)
    process_offset = (guest_address & 0x1FFFFF) + 96
    registers = machine.u.mem_read(machine.syms["psxRegs"], 1024)
    candidates = set()
    for (ram,) in struct.iter_unpack("<I", registers):
        if machine.allocations.get(ram, 0) >= 2 << 20:
            process = ram + process_offset
            if machine.u.mem_read(process, 4) == link and machine.u.mem_read(process + 20, 4) == link:
                candidates.add(process)
    assert len(candidates) == 1, f"Could not identify the active Crash object: {candidates}"
    return candidates.pop() + 32


def record_gameplay(machine, player, output):
    """Measure changed game images during two seconds of forward movement and a jump."""
    surface = machine.call(machine.syms["retail_pixels"])
    origin = struct.unpack("<3i", machine.u.mem_read(player, 12))
    previous = machine.u.mem_read(surface, 320 * 240 * 2)
    frames, durations = [], []
    changes = 0
    for frame in range(100):
        touch(machine, UP | (CROSS if 28 <= frame < 46 else 0))
        current = machine.u.mem_read(surface, 320 * 240 * 2)
        changed = current != previous
        changes += changed
        if not frames or changed or frame in (28, 46):
            frames.append(frame_image(machine))
            durations.append(20)
        else:
            durations[-1] += 20
        previous = current
    end = struct.unpack("<3i", machine.u.mem_read(player, 12))
    assert origin[2] != end[2] and changes > 0, "Holding Up should advance into the level"

    # A single palette keeps the controls and the scene's colours stable in the GIF.
    atlas = Image.new("RGB", (432, 240 * 6))
    for i in range(6):
        atlas.paste(frames[i * (len(frames) - 1) // 5], (0, 240 * i))
    palette = atlas.quantize(colors=256)
    frames = [frame.quantize(palette=palette, dither=Image.Dither.NONE) for frame in frames]
    frames[0].save(
        output / "gameplay.gif",
        save_all=True,
        append_images=frames[1:],
        duration=durations,
        loop=0,
        optimize=False,
        disposal=1,
    )
    result = dict(
        pal_updates=100,
        simulated_seconds=2,
        changed_game_frames=changes,
        start_position=origin,
        end_position=end,
    )
    (output / "scroll.json").write_text(json.dumps(result, indent=2) + "\n")


def check_slices(folder):
    profile = dict(largest_block=4 << 20, heap_blocks=[2 << 20, 1 << 20, 512 << 10, 512 << 10])
    whole, sliced = [Machine("ps1", DiscFiles(folder), **profile) for _ in range(2)]

    # Advance time inside each simulated heartbeat so the ARM interpreter
    # exercises its real deadline check. The ordinary replay freezes this clock.
    def ticking_clock():
        sliced.now += 500
        return sliced.now & 0xffffffff

    sliced.uptime_us = ticking_clock
    expected_ram, actual_ram = [next(p for p, size in m.allocations.items() if size == 2 << 20)
                                for m in (whole, sliced)]
    callbacks = 0
    for frame in range(16):
        touch(whole)
        for _ in range(512):
            touch(sliced)
            callbacks += 1
            if struct.unpack("<I", sliced.u.mem_read(sliced.syms["drawn"], 4))[0] == frame + 1:
                break
        else:
            raise AssertionError("sliced CPU never finished the frame")
        assert whole.u.mem_read(expected_ram, 2 << 20) == sliced.u.mem_read(actual_ram, 2 << 20)
        assert whole.u.mem_read(FB, 432 * 240 * 4) == sliced.u.mem_read(FB, 432 * 240 * 4)
    assert callbacks > 16 and sliced.files.reads == whole.files.reads
    print(f"16 frames in {callbacks} callbacks, identical guest RAM, LCD buffers and disc reads")
    print(sliced.files.last_diagnostic.decode(), end="")


def check_pad(m):
    # The standard PS1 pad's active-low buttonStatus field in PadDataS.
    pad = SHARED + 0x8000
    m.u.mem_write(pad, bytes(256))
    def press(expected, *points):
        m.ticks(1, *points)
        m.now += 20000 - 16743
        m.call(m.syms["PAD1_readPort"], pad, 0)
        status = struct.unpack("<H", m.u.mem_read(pad + 12, 2))[0]
        assert status == (0xffff ^ expected), (points, hex(status), hex(expected))

    # Bit positions from the PlayStation wire format, independent of the UI's flags.
    cases = [
        (0, (184, 18), (88, 18)),   # Select
        (3, (248, 18), (152, 18)),   # Start
        (4, (43, 168), (43, 360)),     # Up
        (5, (71, 196), (71, 388)),     # Right
        (6, (43, 224), (43, 416)),     # Down
        (7, (15, 196), (15, 388)),     # Left
        (8, (26, 20), (26, 200)),      # L2
        (9, (406, 20), (214, 200)),    # R2
        (10, (26, 54), (74, 200)),     # L1
        (11, (406, 54), (166, 200)),   # R1
        (12, (378, 156), (186, 348)),  # Triangle
        (13, (408, 186), (216, 378)),  # Circle
        (14, (378, 216), (186, 408)),  # Cross
        (15, (348, 186), (156, 378)),  # Square
    ]
    for wide in (True, False):
        points = {bit: landscape if wide else portrait for bit, landscape, portrait in cases}
        for bit, xy in points.items():
            press(1 << bit, xy)
        # Outside the painted glyphs and rectangles, plus a gap shared by two face halos.
        for bit, dx, dy in [(0, 0, 17), (3, 0, 17), (14, 0, -19), (15, -24, 0),
                            (12, 0, -24), (14, -14, -14), (4, 0, -19)]:
            x, y = points[bit]
            press(1 << bit, (x + dx, y + dy))
        diagonal = (63, 176) if wide else (63, 368)
        press((1 << 4) | (1 << 5) | (1 << 14), diagonal, points[14])
        press((1 << 10) | (1 << 9), points[10], points[9])
        press(0)
        m.turn()
        # Re-align the PAL clock after crossing the raw surface's 60 Hz turn ticks.
        m.now += 2 * (20000 - 16743)
    print("Both layouts: 14 digital controls, padded edges, overlap, diagonal+jump, L1+R2 and release passed")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("disc", type=Path)
    cli.add_argument("out", type=Path)
    cli.add_argument("--frames", type=int, default=LEVEL_FRAME)
    cli.add_argument("--check-slices", action="store_true")
    cli.add_argument("--check-pad", action="store_true")
    args = cli.parse_args()
    if args.check_slices:
        check_slices(args.disc)
        return
    args.out.mkdir(exist_ok=True, parents=True)
    files = DiscFiles(args.disc)
    start = time.monotonic()
    m = Machine("ps1", files, largest_block=4 << 20, heap_blocks=[2 << 20, 1 << 20, 512 << 10, 512 << 10])
    print("boot seconds", round(time.monotonic() - start, 3), files.reads[:10], flush=True)
    assert m.u.mem_read(m.syms["ps1_demo"], 1) == b"\0"
    assert m.call(m.syms["retail_period"]) == 20000
    if args.check_pad:
        check_pad(m)
        return
    for f in range(args.frames):
        touch(m, route(f))
        if f in (0, 9, 49, 99) or f % 100 == 99:
            frame_image(m).save(args.out / f"frame-{f + 1:04}.png")
            print(
                f + 1,
                "page loads",
                len(files.reads),
                "host seconds",
                round(time.monotonic() - start, 1),
                flush=True,
            )
    if args.frames != LEVEL_FRAME:
        return
    ctx = m.u.context_save()
    areas = [
        (begin, end - begin + 1)
        for begin, end, _ in m.u.mem_regions()
        if begin in (BASE, HEAP, FB, SHARED)
    ]
    snapshot = [(addr, bytes(m.u.mem_read(addr, length))) for addr, length in areas]
    now = m.now
    states = []
    positions = {}
    player = find_crash_position(m)

    restored_free, restored_allocations = list(m.free_blocks), dict(m.allocations)

    def restore_level():
        m.free_blocks = list(restored_free)
        m.allocations = dict(restored_allocations)
        for addr, data in snapshot:
            m.u.mem_write(addr, data)
        m.u.context_restore(ctx)
        m.now = now

    for name, keys in [("idle", 0), ("right", RIGHT), ("jump", CROSS)]:
        restore_level()
        for _ in range(24):
            touch(m, keys)
        positions[name] = struct.unpack("<3i", m.u.mem_read(player, 12))
        # The app's 320x240 game buffer excludes control highlights.
        raw = bytes(m.u.mem_read(m.call(m.syms["retail_pixels"]), 320 * 240 * 2))
        image = Image.frombytes("RGB", (320, 240), raw, "raw", "BGR;16")
        states.append(image)
        image.save(args.out / f"{name}.png")
    changed = [
        sum(a != b for a, b in zip(states[0].get_flattened_data(), image.get_flattened_data()))
        for image in states[1:]
    ]
    print("game pixels different from idle (Right, Cross)", changed, flush=True)
    print("Crash position (X, Y, Z)", positions, flush=True)
    assert positions["right"][0] > positions["idle"][0], "Right should move Crash horizontally"
    assert positions["jump"][1] > positions["idle"][1], "Cross should lift Crash above idle"
    assert min(changed) > 100
    sheet = Image.new("RGB", (960, 266), "#18232d")
    draw = ImageDraw.Draw(sheet)
    for i, (im, name) in enumerate(zip(states, ["Idle", "Hold Right", "Press Cross to jump"])):
        sheet.paste(im, (i * 320, 0))
        draw.text((i * 320 + 6, 246), name, fill="white")
    sheet.save(args.out / "controls.png")
    (args.out / "results.json").write_text(
        json.dumps(
            dict(
                frames=args.frames,
                input_comparison_frames=24,
                player_positions=positions,
                disc_page_reads=len(files.reads),
                unique_disc_pages=len(set(files.reads)),
                right_changed_pixels=changed[0],
                jump_changed_pixels=changed[1],
            ),
            indent=2,
        )
        + "\n"
    )

    restore_level()
    record_gameplay(m, player, args.out)
    frame_image(m).save(args.out / "pad-landscape.png")
    m.turn()
    frame_image(m).save(args.out / "pad-portrait.png")


if __name__ == "__main__":
    main()
