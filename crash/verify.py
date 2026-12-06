"""Cold-start the packaged ARM app. Drive only resident touch input; read diagnostics and the LCD."""

import argparse
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import time
import zipfile
from pathlib import Path

from PIL import Image

here = Path(__file__).resolve().parent
root = here.parents[2]
sys.path.insert(0, str(here.parent))
from check import Machine, NAME, SHARED

parser = argparse.ArgumentParser()
parser.add_argument('--artifacts', type=Path)
parser.add_argument('--data', type=Path, default=root / 'build/nano-c1/Data')
parser.add_argument('--gpu', action='store_true')
parser.add_argument('--legacy-controls', action='store_true')
parser.add_argument('--profile-beach', action='store_true', help='Count ARM instructions in three beach frames')
parser.add_argument('--beach-only', action='store_true', help='Stop after timing the same 175 Beach frames')
parser.add_argument('--output', type=Path, default=root / "build/nano-c1/verified")
args = parser.parse_args()
out = args.output
data = args.data
out.mkdir(parents=True, exist_ok=True)
evidence = out / "captures"
evidence.mkdir(exist_ok=True)
NAME["crash"] = "Native Crash"
package = here.parent / "build/crash.zip"
elf = here / "build/crash.reloc.elf"
if args.artifacts:
    package = args.artifacts / "crash.zip"
    elf = args.artifacts / "crash/crash.reloc.elf"
with zipfile.ZipFile(package) as archive:
    assert sorted(Path(n).name for n in archive.namelist()) == [
        "app.hbapp",
        "icon.bin",
        "manifest.napp",
    ]
    payload = archive.read("Native Crash.nanoapp/app.hbapp")
if not args.artifacts:
    assert payload == (here / "build/crash.hbapp").read_bytes()
symbols = subprocess.check_output(["arm-none-eabi-nm", str(elf)], text=True)
assert " C1Step" in symbols and " GoolUpdateObjects" in symbols
assert all(n not in symbols.lower() for n in ("pcsx", "psxcpu", "retro_run"))
files = {
    "/" + str(f.relative_to(data.parent)): f.read_bytes()
    for f in data.rglob("*")
    if f.is_file()
}
assert files and all(path.startswith("/Data/Crash/") for path in files)
# Per-allocation limit and total simulated heap are separate assumptions.
if args.gpu:
    sys.path.insert(0, str(here.parent / "crash-gpu"))
    from machine import NativeSurface
    Machine = NativeSurface
machine = Machine("crash", files, largest_block=2 << 20, heap_blocks=[2 << 20] * 7, artifacts=args.artifacts)
tape = [
    mask
    for mask, count in json.loads((here / "beach-inputs.json").read_text())
    for _ in range(count)
]
clock_start = time.monotonic()
journ = (out / "run.log").open("w", buffering=1)


def log(s):
    print(s, flush=True)
    print(s, file=journ)


def u32(symbol):
    return int.from_bytes(machine.u.mem_read(machine.syms[symbol], 4), "little")


def observe():
    return struct.unpack("<12i", machine.u.mem_read(machine.syms["observation"], 48))


def capture(name):
    pixels, w, h = machine.rgb()
    image = Image.frombytes("RGB", (w, h), pixels)
    image.save(evidence / (name + ".png"))
    return hashlib.sha256(pixels).hexdigest()


def press(mask):
    pts = []
    if mask & 15:
        pts.append(
            (
                (26 if args.legacy_controls else 43) + (-20 if mask & 4 else 20 if mask & 8 else 0),
                (183 if args.legacy_controls else 196) + (-24 if mask & 1 else 24 if mask & 2 else 0),
            )
        )
    if mask & 32:
        pts.append((400, 203) if args.legacy_controls else (378, 216))  # Cross
    if mask & 16:
        pts.append((400, 151) if args.legacy_controls else (348, 186))  # Square
    # The common harness supplies finger 0 and 1. Populate the third physical
    # contact for simultaneous direction, jump and spin.
    mx, my = machine.pos(*pts[2]) if len(pts) > 2 else (0, 0)
    machine.u.mem_write(
        SHARED + 80, struct.pack("<4i", 2, 0 if len(pts) > 2 else 255, mx, my)
    )
    previous = u32("c1_ticks")
    for _ in range(5):
        machine.ticks(1, *pts)
        if u32("c1_ticks") != previous:
            assert u32("c1_ticks") == previous + 1
            return
    raise RuntimeError("C1 failed to advance within five 60 Hz heartbeats")


log(
    f"cold launch 1; packaged ARM SHA256 {machine.app_sha256}; ZIP SHA256 {hashlib.sha256(package.read_bytes()).hexdigest()}"
)
log(
    f"C1 only; imported PAL SCES-00344; {len(files)} level files; no BIOS, PCSX core, guest executable, save or snapshot supplied"
)
log(
    "simulator heap: seven 2 MiB blocks after app loading; Nano services mocked; packaged gameplay and rendering code unmodified"
)
last = None
stage = -1
levels = []
still = []
after = None
images = {}
tally = 0
path = []
beach_wall = 0.0
beach_frames = 0
beach_hash = hashlib.sha256()
beach_timing = False
previous_z = 0
profiler = None
if args.profile_beach:
    import runpy
    profiler = runpy.run_path(str(here / "profile-frame.py"))["FrameProfile"](elf)
def write_timing():
    assert beach_frames == 175, beach_frames
    (out / "beach-performance.json").write_text(json.dumps(dict(
        game_frames=beach_frames, simulator_callback_seconds=None if profiler else beach_wall,
        raw_frames_sha256=beach_hash.hexdigest(), app_sha256=machine.app_sha256
    ), indent=2) + "\n")

for i in range(len(tape) + 1600):
    if i < len(tape):
        mask = tape[i]
    elif last == 0x19 and stage < 100:
        mask = 0
    elif last == 0x0C:
        mask = 1 if stage >= 110 else 0
    else:
        mask = 32 if (stage + 1) % 55 in (0, 1, 2) else 0
    begin = time.perf_counter()
    if profiler and beach_timing and beach_frames in (0, 87, 174):
        profiler.sample(machine, lambda: press(mask), beach_frames + 1)
    else:
        press(mask)
    elapsed = time.perf_counter()-begin
    st = observe()
    lid, spawn, x, y, z, deaths, boxes, state, map_node, progress, used, peak = st
    if lid == 9 and spawn:
        if beach_timing:
            beach_wall += elapsed
            beach_frames += 1
            if args.gpu:
                beach_hash.update(machine.rgb()[0])
            else:
                beach_hash.update(machine.u.mem_read(u32("crash_native_pixels"), 256*120*2))
            if z <= 30000000:
                beach_timing = False
                if profiler:
                    profiler.write(out / "instructions.json", machine.app_sha256)
                if args.beach_only:
                    write_timing()
                    log("Completed the matched 175-frame Beach sample.")
                    sys.exit(0)
        elif not beach_frames and previous_z > 34000000 >= z > 33100000:
            beach_timing = True
        previous_z = z
    if lid != last:
        levels.append(lid)
        stage = 0
        last = lid
        log(
            f"tick {i + 1}: entered 0x{lid:02X}; actor {spawn}; position {(x, y, z)}; map node {map_node}; live heap {used} bytes"
        )
    else:
        stage += 1
    path.append([i + 1, mask, *st])
    name = None
    if lid == 0x19 and len(levels) == 1 and stage == 310:
        name = "01-title"
    if lid == 9 and stage == 195:
        name = "02-beach-spawn"
    if lid == 9 and stage == 1050:
        name = "03-beach-play"
    if (
        lid == 9
        and 10340000 < z < 10430000
        and y > 6300000
        and "04-beach-exit" not in images
    ):
        name = "04-beach-exit"
    if lid == 45:
        tally = max(tally, boxes // 256)
        if stage == 355:
            name = "05-box-tally"
        if stage == 410:
            name = "06-box-tally-final"
    if lid == 25 and len(levels) > 2 and stage == 82:
        name = "07-island-map"
    if lid == 12:
        if 90 <= stage <= 108:
            still.append((x, y, z))
        if stage == 110:
            name = "08-jungle-idle"
        if stage == 145:
            assert spawn and len(set(still)) <= 3 and abs(z - still[-1][2]) > 65536, (
                st,
                still,
            )
            name = "09-jungle-move"
            after = (x, y, z)
    if name:
        images[name] = capture(name)
        log(
            f"tick {i + 1}: capture {name}; position {(x, y, z)}; box counter {boxes // 256}"
        )
    if i % 240 == 0:
        log(
            f"tick {i + 1}: 0x{lid:02X}; position {(x, y, z)}; simulator wall {time.monotonic() - clock_start:.1f}s"
        )
    if after:
        break
else:
    raise AssertionError(f"Jungle movement unverified; reached {levels}; final {st}")
assert levels == [25, 9, 45, 25, 12] and tally > 0 and "06-box-tally-final" in images, (
    levels,
    tally,
)
assert images["08-jungle-idle"] != images["09-jungle-move"]
if not args.legacy_controls:
    machine.ticks(5)
    assert u32("paused") == 0
    machine.ticks(8, (248, 34))
    machine.ticks(5)
    assert u32("paused") == 1, "Start did not open the Jungle Rollers pause menu"
    images["10-pause-menu"] = capture("10-pause-menu")
    machine.ticks(8, (248, 34))
    machine.ticks(5)
    assert u32("paused") == 0, "Start did not resume Jungle Rollers"
    log("The padded Start target opened the game's pause menu and resumed Jungle Rollers.")
    checks = {
        "triangle": ((378,156),0x10), "circle": ((408,186),0x20),
        "cross": ((378,216),0x40), "square": ((348,186),0x80),
        "L1": ((26,54),4), "L2": ((26,20),1), "R1": ((406,54),8), "R2": ((406,20),2),
        "select padded": ((184,34),0x100), "start padded": ((248,34),0x800),
        "up": ((43,168),0x1000), "down": ((43,224),0x4000),
        "left": ((15,196),0x8000), "right": ((71,196),0x2000),
        "diagonal": ((62,176),0x3000),
    }
    for name, (point, bits) in checks.items():
        machine.ticks(3, point)
        assert u32("crash_native_pad") == bits, (name, u32("crash_native_pad"), bits)
        machine.ticks(3)
        assert u32("crash_native_pad") == 0
    machine.ticks(3, (62,176), (378,216))
    assert u32("crash_native_pad") == 0x3040
    log("PS1 digital pad: fourteen controls, padded Start/Select, diagonal plus Cross, and release passed.")
release = int.from_bytes(machine.u.mem_read(SHARED + 36, 4), "little")
assert machine.call(release) == 1 and not machine.allocations
log(
    f"PASS. Single cold session {[hex(n) for n in levels]}. Missed-box tally {tally}. Jungle idle {still[-1]}, then hold Up to {after}. Peak engine heap {peak} bytes. Home released all tracked allocations."
)
(out / "trace.json").write_text(json.dumps(path, separators=(",", ":")))
write_timing()
(out / "result.json").write_text(
    json.dumps(
        dict(
            app_sha256=machine.app_sha256,
            gpu_triangles=u32("gpu_triangles") if args.gpu else None,
            levels=levels,
            boxes_missed=tally,
            peak_engine_heap=peak,
            jungle_idle=still[-1],
            jungle_up=after,
            captures=images,
            game_ticks=len(path),
        ),
        indent=2,
    )
    + "\n"
)
shutil.copyfile(package, out / "Native-Crash.zip")
