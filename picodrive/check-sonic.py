"""Reach Green Hill in Sonic 1 by touch, prove Right moves the game, and count CPU work per update.

Usage: check-sonic.py ROM [core ...]   (cores: picodrive, genesis; default both)

The simulator cannot time the GPU, the driver or real caches. It counts ARM/Thumb instructions
the app executes per 60 Hz update (emulation plus the software present the simulator uses).
"""

import sys
import struct
import tempfile
import zipfile
from pathlib import Path
from PIL import Image, ImageDraw
from unicorn import UC_HOOK_BLOCK
from unicorn.arm_const import UC_ARM_REG_CPSR

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from check import Machine, ROOT  # noqa: E402

rom = Path(sys.argv[1]).read_bytes()
cores = sys.argv[2:] or ["picodrive", "genesis"]
START, RIGHT = (216, 18), (77, 188)


def game_area(m):
    image, w, h = m.rgb()
    return Image.frombytes("RGB", (w, h), bytes(image)).crop((56, 0, 376, 240))


def count_instructions(m, ticks):
    cache, total = {}, [0]

    def block(u, addr, size, _):
        key = (addr, size)
        n = cache.get(key)
        if n is None:
            if u.reg_read(UC_ARM_REG_CPSR) & 0x20:  # Thumb: 32-bit if first halfword >= 0xE800
                code, i, n = bytes(u.mem_read(addr, size)), 0, 0
                while i < size:
                    i += 4 if struct.unpack_from("<H", code, i)[0] >> 11 >= 0x1D else 2
                    n += 1
            else:
                n = size // 4
            cache[key] = n
        total[0] += n

    hook = m.u.hook_add(UC_HOOK_BLOCK, block)
    m.u.ctl_flush_tb()  # blocks translated before the hook was added would not call it
    m.ticks(ticks)
    m.u.hook_del(hook)
    return total[0] / ticks


results = {}
for core in cores:
    path = "/Data/Genesis/Game.md"
    kwargs = {}
    if core == "genesis":  # package the current Gwenesis build so image and symbols agree
        artifacts = Path(tempfile.mkdtemp())
        built = ROOT.parent / "nano-genesis/build"
        (artifacts / "genesis").mkdir()
        (artifacts / "genesis/nano_genesis.reloc.elf").symlink_to(built / "nano_genesis.reloc.elf")
        with zipfile.ZipFile(artifacts / "Genesis.zip", "w") as z:
            z.write(built / "nano_genesis.hbapp", "Genesis.nanoapp/app.hbapp")
        kwargs["artifacts"] = artifacts
    m = Machine(core, {path: rom}, **kwargs)
    for t in range(700):
        m.ticks(1, *([START] if t % 110 in (70, 71) else []))
    m.ticks(500)
    for _ in range(3):  # an extra Start press may have paused the game: unpause if the frame is frozen
        still = game_area(m).tobytes()
        m.ticks(30)
        if game_area(m).tobytes() != still:
            break
        m.ticks(2, START)
        m.ticks(60)
    ctx, saved_now = m.u.context_save(), m.now
    snapshot = [(b, bytes(m.u.mem_read(b, e - b + 1))) for b, e, _ in m.u.mem_regions()]
    before = game_area(m)
    per_update = count_instructions(m, 60)
    m.ticks(60)
    idle = game_area(m)
    for addr, data in snapshot:
        m.u.mem_write(addr, data)
    m.u.context_restore(ctx)
    m.now = saved_now
    m.ticks(120, RIGHT)
    right = game_area(m)
    changed = sum(x != y for x, y in zip(idle.tobytes(), right.tobytes())) // 3
    results[core] = per_update
    sheet = Image.new("RGB", (3 * 320, 260), "#19242e")
    pen = ImageDraw.Draw(sheet)
    for n, (img, title) in enumerate([(before, "Green Hill"), (idle, "Idle 120 updates"), (right, "Right 120 updates")]):
        sheet.paste(img, (n * 320, 0))
        pen.text((n * 320 + 7, 244), title, fill="white")
    sheet.save(ROOT / "build" / f"green-hill-{core}.png")
    print(f"{core}: Idle vs Right changed {changed:,} of 76,800 pixels; {per_update / 1e6:.2f} M instructions per update")
    assert changed > 4000, f"{core}: Right did not move Sonic"

if len(results) == 2:
    print(f"PicoDrive / Gwenesis instructions per update: {results['picodrive'] / results['genesis']:.2f}")
