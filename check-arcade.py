"""Drive the single packaged icon, SDK core loader, game pickers and Home cleanup."""
import argparse
import struct
import zipfile
from pathlib import Path

from elftools.elf.elffile import ELFFile
from PIL import Image
from check import Machine, ROOT, FB, SHARED

CORES = ("genesis", "pocket", "advance", "ps1", "picodrive")
FOLDERS = ("Genesis", "Pocket", "Advance", "PS1", "Genesis")


class Disk(dict):
    def __init__(self, directory, package=ROOT / "build/NanoArcade.zip"):
        super().__init__()
        self.directory = directory
        with zipfile.ZipFile(package) as z:
            assert z.testzip() is None
            apps = {p.split("/")[1] for p in z.namelist() if p.startswith("Apps/")}
            assert apps == {"Arcade.nanoapp"}
            manifest=z.read("Apps/Arcade.nanoapp/manifest.napp")
            header=struct.calcsize("<9I")
            assert manifest[:4]==b"HBNP" and struct.unpack_from("<4sHH",manifest,header)==(b"HBAP",1,2), "NanoApps must create a GL surface"
            for name in z.namelist():
                if name.startswith("Apps/"):
                    self["/" + name] = z.read(name)

    def get(self, name, default=None):
        if super().__contains__(name):
            return super().get(name)
        if name.startswith("/Data/"):
            path = self.directory / name[6:]
            if path.is_file():
                return path.read_bytes()
        return default

    def __contains__(self, name):
        return self.get(name) is not None


class Arcade(Machine):
    def __init__(self, disk, **kwargs):
        self.artifacts = kwargs.get("artifacts")
        self.module_hooks = []
        super().__init__("arcade", disk, **kwargs)
        self.wide = False

        from gl_simulator import GLPanel
        self.panel=GLPanel(self)
        self.ticks(1)

    def call(self, addr, *args):
        if not args and addr==getattr(self, "frame", None):
            return super().call(addr,240,432,self.now//16743)
        return super().call(addr,*args)

    def rgb(self):
        return self.panel.rgb(self.wide)

    def running(self):
        # The system picker is a valid idle frame. Game state is checked after selection.
        return True

    def sync_code(self, base, size, *_):
        # The real SDK has now verified, relocated and zeroed the core from the ZIP.
        # Bind the same simulated disk/heap services as for a standalone NanoApp.
        super().sync_code(base, size)
        if self.module_loaded():
            # A game can load an optional native block module inside its core.
            return 0
        # A core can flush its JIT cache while entry() is still initializing.
        # Only a relocated module image starts at the launcher's arena base.
        if not any(0 <= base - allocation < 32 for allocation in self.allocations):
            return 0
        for hook in self.module_hooks:
            self.u.hook_del(hook)
        file = (ROOT.parent / "nano-genesis/build/nano_genesis.reloc.elf" if self.core == "genesis"
                else ROOT / self.core / "build" / (self.core + ".reloc.elf"))
        if self.core == "advance" and "test_phase" in self.syms and self.word(self.syms["test_phase"]) != 2:
            file = ROOT.parents[1] / "build/nano-gpsp/advance/advance.reloc.elf"
        if self.artifacts is not None:
            candidate = Path(self.artifacts) / self.core / file.name
            if candidate.is_file():
                file = candidate
        with file.open("rb") as f:
            self.module = {s.name: base + s["st_value"] for s in
                           ELFFile(f).get_section_by_name(".symtab").iter_symbols() if s.name}
        self.module_hooks = self.install_services(self.module)
        return 0

    def word(self, addr):
        return int.from_bytes(self.u.mem_read(addr, 4), "little")

    def choose(self, core):
        self.core = core
        self.ticks(1)
        self.ticks(1, (100, 88 + 62 * CORES.index(core)))
        self.ticks(1)

    def module_loaded(self):
        return bool(self.word(self.syms["game_frame"]))

    def home(self):
        prepare = self.word(SHARED + 36)
        assert prepare and self.call(prepare) == 1
        assert not self.allocations and not self.word(SHARED + 24) and not self.module_loaded()
        self.panel.open_view()
        self.u.mem_write(self.sp, struct.pack("<I", SHARED))
        self.frame = self.call(self.syms["payload_entry"], 0, FB, 240, 432)
        self.wide = False

    def select_game(self, slot):
        assert self.module_loaded() and self.call(self.module["nano_library_waiting"])
        for _ in range(slot // 5):
            self.ticks(1, (208, 315))
            self.ticks(1)
        self.ticks(1, (110, 54 + (slot % 5) * 48))
        assert not self.call(self.module["nano_library_waiting"])
        assert self.u.mem_read(self.module["running"], 1) == b"\1"
        self.wide = True
        self.ticks(2)

    def check_panel(self, output):
        rgb, width, height = self.rgb()
        lcd = Image.frombytes("RGB", (width, height), rgb)
        points = [(0, 0), (2, 115), (429, 115)] if self.wide else [(1, 253), (118, 357), (238, 388)]
        assert all(lcd.getpixel(p) == (0, 0, 0) for p in points), (self.core, self.wide, [lcd.getpixel(p) for p in points])
        pad_image = lcd.crop((0, 125, 58, 207) if self.wide else (0, 256, 100, 381))
        assert any(min(pixel) > 160 for pixel in pad_image.get_flattened_data()), "missing D-pad artwork"
        lcd.save(output / f"{self.core}-{'landscape' if self.wide else 'portrait'}.png")


def check(directory, output):
    disk = Disk(directory)
    app = Arcade(disk)
    output.mkdir(parents=True, exist_ok=True)
    Image.frombytes("RGB", (240, 432), app.rgb()[0]).save(output / "systems.png")
    for core, folder in zip(CORES, FOLDERS):
        app.choose(core)
        assert app.module_loaded()
        app.ticks(1, (198, 21))  # < Systems
        assert not app.module_loaded() and not app.allocations
        titles = disk.get(f"/Data/{folder}/library.txt").decode().splitlines()
        for slot, title in enumerate(titles):
            app.choose(core)
            app.select_game(slot)
            if slot == 0:
                app.check_panel(output)
                button = (20, 120)
                app.ticks(1, button)
                app.wide = False
                app.ticks(1)
                assert app.u.mem_read(app.module["wide"], 1) == b"\0"
                app.check_panel(output)
            app.home()
            print(f"{folder} | {title} | opened, Home released all allocations", flush=True)
    # A missing, corrupted or too-large core must leave the menu usable.
    path = "/Apps/Arcade.nanoapp/pocket.hbapp"
    original = disk.pop(path)
    app.choose("pocket")
    assert not app.module_loaded() and not app.allocations
    damaged = bytearray(original)
    damaged[40] ^= 1
    disk[path] = bytes(damaged)
    app.choose("pocket")
    assert not app.module_loaded() and not app.allocations
    disk[path] = original
    app.choose("pocket")
    assert app.module_loaded()
    app.home()
    small = Arcade(disk, largest_block=1024*1024)
    small.choose("ps1")
    assert not small.module_loaded() and not small.allocations
    small.choose("pocket")
    assert small.module_loaded()
    small.home()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    check(args.data, args.output)
