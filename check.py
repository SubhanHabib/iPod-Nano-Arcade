"""Run a distributed HRL1 ARM NanoApp. Only disk, allocator, touch and clock are simulated."""

import argparse
import hashlib
import struct
import zipfile
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_PC,
    UC_ARM_REG_LR,
    UC_ARM_REG_SP,
)

ROOT = Path(__file__).resolve().parent
REGS = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]
BASE, SHARED, FB, HEAP, STOP = 0x1000000, 0x2000000, 0x2200000, 0x3000000, 0x6000000
NAME = {"pocket": "Pocket", "advance": "Advance", "ps1": "PS1 Lab", "genesis": "Genesis", "picodrive": "PicoDrive"}


class Machine:
    def __init__(self, core, files, largest_block=32 << 20, heap_blocks=None, artifacts=None, pcm=None):
        self.core, self.files = core, files
        self.now, self.wide, self.contacts = 0, True, []
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        build = ROOT / core / "build"
        package = ROOT / "build" / f"{core}.zip"
        elf_name = core
        if core == "genesis":
            build = ROOT.parent / "nano-genesis" / "build"
            package = build / "Genesis.zip"
            elf_name = "nano_genesis"
        if artifacts is not None:
            build = Path(artifacts) / core
            package = Path(artifacts) / ("Genesis.zip" if core == "genesis" else core + ".zip")
        if core == "arcade":
            package = (Path(artifacts) if artifacts is not None else ROOT / "build") / "NanoArcade.zip"
        with zipfile.ZipFile(package) as z:
            member = "Apps/Arcade.nanoapp/app.hbapp" if core == "arcade" else NAME[core] + ".nanoapp/app.hbapp"
            payload = z.read(member)
        self.app_sha256 = hashlib.sha256(payload).hexdigest()
        magic, entry, size, span, count, align = struct.unpack_from("<6I", payload)
        assert magic == 0x314C5248 and BASE % align == 0 and len(payload) == 24 + size + 4 * count
        assert max(span, len(payload)) + align + (256 << 10) <= largest_block, "resident loader RAM limit"
        image = bytearray(payload[24 : 24 + size])
        for (offset,) in struct.iter_unpack("<I", payload[24 + size :]):
            struct.pack_into("<I", image, offset, BASE + struct.unpack_from("<I", image, offset)[0])
        u.mem_map(BASE, (span + 4095) & ~4095)
        u.mem_write(BASE, bytes(image))
        # The resident allocates the app image first. Model the remaining blocks
        # independently so two SDK allocations cannot alias or cross a fragment.
        blocks = heap_blocks if heap_blocks is not None else [largest_block]
        self.free_blocks, self.allocations = [], {}
        pos = HEAP
        for length in blocks:
            self.free_blocks.append((pos, length))
            pos += (length + 4095) // 4096 * 4096 + 4096
        for addr, n in [(SHARED, 0x40000), (FB, 0x66000), (HEAP, pos - HEAP - 4096), (STOP, 4096)]:
            u.mem_map(addr, n)
        with (build / f"{elf_name}.reloc.elf").open("rb") as f:
            self.syms = {
                s.name: BASE + s["st_value"]
                for s in ELFFile(f).get_section_by_name(".symtab").iter_symbols()
                if s.name
            }

        def path(addr):
            name = bytearray()
            for offset in range(128):
                char = u.mem_read(addr + offset, 1)
                if char == b"\0":
                    return name.decode()
                name.extend(char)
            raise ValueError("Unterminated NanoApps file path")

        def rtc(addr, *_):
            from datetime import datetime, timedelta
            clock = datetime(2000, 1, 1) + timedelta(microseconds=self.now)
            u.mem_write(addr, struct.pack("<5BxHB", clock.second, clock.minute, clock.hour,
                                          clock.day, clock.month, clock.year, (clock.weekday()+1)%7))
            return 0

        def read(addr, dest, n):
            data = files.get(path(addr), b"")[:n]
            if data:
                u.mem_write(dest, data)
            return len(data)

        def write(addr, src, n):
            files[path(addr)] = bytes(u.mem_read(src, n))
            return 1

        def touch(addr, *_):
            x, y = self.contacts[0] if self.contacts else (0, 0)
            u.mem_write(addr, struct.pack("<hhi", x, y, bool(self.contacts)))
            return 0

        def allocate(n, *_):
            n = (n + 7) & ~7
            candidates = [(space, i, addr) for i, (addr, space) in enumerate(self.free_blocks) if space >= n]
            if not candidates or not n:
                return 0
            space, i, addr = min(candidates)
            self.free_blocks.pop(i)
            if space > n:
                self.free_blocks.append((addr + n, space - n))
            self.allocations[addr] = n
            return addr

        def free(addr, *_):
            if addr:
                self.free_blocks.append((addr, self.allocations.pop(addr)))
                merged = []
                for start, space in sorted(self.free_blocks):
                    if merged and sum(merged[-1]) == start:
                        prev, size = merged.pop()
                        merged.append((prev, size + space))
                    else:
                        merged.append((start, space))
                self.free_blocks = merged
            return 0

        stream_data, stream_pos = b"", 0

        def disc_open(addr, *_):
            nonlocal stream_data, stream_pos
            stream_data, stream_pos = files.get(path(addr), b""), 0
            return bool(stream_data)

        def disc_read(dest, size, *_):
            nonlocal stream_pos
            chunk = stream_data[stream_pos:stream_pos + size]
            if chunk:
                u.mem_write(dest, chunk)
            stream_pos += len(chunk)
            return len(chunk)

        def pcm_output(addr, frames, rate):
            if pcm is not None:
                pcm(bytes(u.mem_read(addr, frames*4)), rate)
            return 0
        services = {
            "hb_os_heap_largest": lambda *_: max((n for _, n in self.free_blocks), default=0),
            "hb_os_heap_free": lambda *_: sum(n for _, n in self.free_blocks),
            "hb_os_alloc": allocate,
            "hb_os_free": free,
            "nano_disc_open": disc_open,
            "nano_disc_read": disc_read,
            "nano_disc_close": lambda *_: 0,
            "hb_rtc_read": rtc,
            "hb_fs_read": read,
            "hb_fs_read_at": read,
            "hb_fs_read_chunked": read,
            "hb_fs_write": write,
            "hb_fs_remove": lambda addr, *_: files.pop(path(addr), None) is not None,
            "hb_fs_mkdir": lambda *_: 1,
            "hb_fs_exists": lambda addr, *_: path(addr) in files,
            "hb_fs_size": lambda addr, *_: len(files.get(path(addr), b"")),
            "hb_fs_size_at": lambda addr, *_: len(files.get(path(addr), b"")),
            "hb_icache_invalidate": self.sync_code,
            "hb_surface_touch_read": touch,
            "nano_benchmark_activity": lambda *_: 0,
            "hb_time_uptime_us": lambda *_: self.uptime_us(),
            "hb_time_uptime_ms": lambda *_: self.uptime_us() // 1000,
        }
        if pcm is not None:
            services["nano_platform_pcm"] = pcm_output
        self.services = services
        self.install_services(self.syms)
        self.sp = SHARED + 0x3FFF0
        u.mem_write(SHARED, struct.pack("<II", 0x48534248, 2))
        u.mem_write(SHARED + 40, struct.pack("<II", 0x504E5354, 0) + struct.pack("<4i", 0, 255, 0, 0) * 8)
        u.mem_write(self.sp, struct.pack("<I", SHARED))
        self.frame = self.call(BASE + entry, 0, FB, 240, 432)
        assert BASE <= self.frame < BASE + span and (self.running() or self.picking()), (
            "app refused this cartridge at startup"
        )

    def sync_code(self, base, size, *_):
        self.u.ctl_remove_cache(base, base + size)
        return 0

    def install_services(self, symbols):
        hooks = []
        for name, fn in self.services.items():
            if name not in symbols:
                continue
            addr = symbols[name] & ~1

            def service(mu, pc, n, fn):
                r = fn(*(mu.reg_read(reg) for reg in REGS[:3]))
                mu.reg_write(UC_ARM_REG_R0, r)
                mu.reg_write(UC_ARM_REG_PC, mu.reg_read(UC_ARM_REG_LR))

            hooks.append(self.u.hook_add(UC_HOOK_CODE, service, fn, begin=addr, end=addr))
        return hooks

    def uptime_us(self):
        return self.now

    def call(self, addr, *args):
        u = self.u
        u.reg_write(UC_ARM_REG_SP, self.sp)
        u.reg_write(UC_ARM_REG_LR, STOP | 1)
        for reg, v in zip(REGS, args):
            u.reg_write(reg, v)
        try:
            u.emu_start(addr | 1, STOP, timeout=15_000_000)
        except UcError as exc:
            raise RuntimeError(
                f"ARM PC {u.reg_read(UC_ARM_REG_PC) - BASE:#x} on tick {self.now // 16743}"
            ) from exc
        assert u.reg_read(UC_ARM_REG_PC) == STOP, "ARM callback timed out"
        return u.reg_read(UC_ARM_REG_R0)

    def picking(self):
        return "nano_library_waiting" in self.syms and bool(self.call(self.syms["nano_library_waiting"]))

    def running(self):
        return self.u.mem_read(self.syms["running"], 1) == b"\1"

    def pos(self, x, y):
        return (239 - y, x) if self.wide else (x, y)

    def ticks(self, n, *points):
        self.contacts = [self.pos(*p) for p in points]
        x, y = self.contacts[1] if len(points) > 1 else (0, 0)
        self.u.mem_write(SHARED + 64, struct.pack("<4i", 1, 0 if len(points) > 1 else 255, x, y))
        for _ in range(n):
            self.call(self.frame)
            assert self.running() or self.picking(), f"core stopped at tick {self.now // 16743}"
            self.now += 16743

    def turn(self):
        target = (20,120) if self.wide else (120,{"advance":296,"pocket":324}.get(self.core,306))
        self.ticks(1, target)
        self.wide = not self.wide
        self.ticks(1)

    def rgb(self):
        # Read the composited surface in the orientation in which the player sees it.
        w, h = (432, 240) if self.wide else (240, 432)
        raw = self.u.mem_read(FB, 240 * 432 * 4)
        out = bytearray()
        for y in range(h):
            for x in range(w):
                nx, ny = self.pos(x, y)
                i = (ny * 240 + nx) * 4
                out.extend((raw[i + 2], raw[i + 1], raw[i]))
        return bytes(out), w, h

    def ppm(self, name):
        image, w, h = self.rgb()
        (ROOT / "build" / (name + ".ppm")).write_bytes(f"P6\n{w} {h}\n255\n".encode() + image)
        return image, w, h


def color(img, x, y):
    buf, w, _ = img
    i = 3 * (y * w + x)
    return tuple(buf[i : i + 3])


def pocket(path):
    files = {} if path is None else {"/Data/Pocket/Game.gb": path.read_bytes()}
    m = Machine("pocket", files)
    m.ticks(12)
    start = m.ppm("gbc-landscape" if not path else "gb-landscape")
    m.ticks(2, (71, 196), (407, 192))
    m.ticks(3)
    m.ticks(1, (413, 120))
    m.ticks(1)
    saves = [(k, v) for k, v in files.items() if k.endswith(".sav")]
    assert len(saves) == 1 and saves[0][1][8:11] == bytes((81, 3, 1)), saves[0][1][:16]
    m = Machine("pocket", files)
    m.ticks(10)
    m.turn()
    p = m.ppm("gbc-portrait" if not path else "gb-portrait")
    pic = m.u.mem_read(m.syms["handheld_rgb565"], 160 * 144 * 2)
    shades = {v for (v,) in struct.iter_unpack("<H", pic)}
    assert len(shades) == (2 if path else 4), shades
    if not path:
        assert any((v >> 11) > 20 and (v & 31) < 10 for v in shades)
    m.ticks(1, (221, 324))
    m.ticks(1)
    second = [v for v in files.values() if len(v) == len(saves[0][1]) and v[:4] == b"\2\0\0\0"]
    assert second and second[0][8:11] == saves[0][1][8:11]
    return f"{len(shades)} palette colours, Right+A changed the board to 03 and cursor to 01; saved and recovered both in a fresh launch; both orientations."


def advance():
    m = Machine("advance", {})
    m.ticks(8)
    m.ppm("gba-ink-landscape")

    def probe():
        return color(m.rgb(), 200, 50)

    assert probe() == (255, 255, 255), probe()
    m.ticks(8, (407, 192))
    assert probe() == (0, 0, 0), probe()
    m.ticks(8)
    assert probe() == (255, 255, 255), probe()
    m.turn()
    m.ticks(8, (215, 384), (18, 182))
    assert color(m.rgb(), 120, 40) == (0, 0, 0)
    m.ticks(1, (221, 296))
    m.ticks(1)
    assert any(k.endswith(".sav") and len(v) == 0x22008 for k, v in m.files.items())
    m.ppm("gba-ink-portrait")
    return "InkPad displayed white, black while holding A, then white on release; rechecked in portrait; save file written."


def ps1():
    m = Machine("ps1", {})
    m.ticks(1)
    first = m.rgb()

    def stripe(image, y, c):
        return [x for x in range(56, 376) if color(image, x, y) == c]

    c = color(first, 56 + 62, 120)
    bg = color(first, 56 + 200, 120)
    assert c[0] > 200 and c[1] > 130 and c[2] < 100 and c != bg, (c, bg)
    bounds = stripe(first, 120, c)
    m.ticks(16)
    second = m.ppm("ps1-landscape")
    moved = stripe(second, 120, c)
    assert len(bounds) > 25 and moved == [x + 32 for x in bounds]
    assert color(first, 240, 190) == color(second, 240, 190) != bg
    m.turn()
    m.ppm("ps1-portrait")
    assert color(m.rgb(), 160, 150) != bg
    return f"PS-X EXE drew a triangle and floor via GP0; both triangle edges moved exactly 32 pixels in 16 guest VBlanks; landscape and portrait."


def game(path, frames):
    files = {"/Data/Advance/Game.gba": path.read_bytes()}
    m = Machine("advance", files)
    seen = set()
    peak = 0
    for tick in range(frames):
        points = [(248, 18)] if tick % 90 in (65, 66) else []
        m.ticks(1, *points)
        if tick % 15 == 14 or tick == frames - 1:
            buf = bytes(m.u.mem_read(m.syms["_ZL6screen"], 256 * 160 * 2))
            colors = {
                v
                for y in range(0, 160, 3)
                for (v,) in struct.iter_unpack("<H", buf[y * 512 : y * 512 + 480])
            }
            peak = max(peak, len(colors))
            seen.add(hashlib.sha256(buf).digest())
    m.ppm(path.stem)
    assert peak >= 8 and len(seen) >= 2, (peak, len(seen))
    return f"{frames} guest updates, {peak} sampled colours, {len(seen)} distinct sampled framebuffers."


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("core", choices=("pocket", "advance", "ps1", "game"))
    p.add_argument("rom", nargs="?", type=Path)
    p.add_argument("--frames", type=int, default=180)
    args = p.parse_args()
    if args.core == "pocket":
        result = pocket(args.rom)
    elif args.core == "advance":
        result = advance()
    elif args.core == "ps1":
        result = ps1()
    else:
        result = game(args.rom, args.frames)
    print(args.rom.name if args.rom else args.core, result, flush=True)
