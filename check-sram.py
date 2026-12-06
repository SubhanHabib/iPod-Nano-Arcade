"""Check real GBA bus reads/writes, cold relaunch and fallback from an interrupted save."""

from pathlib import Path
import subprocess
import tempfile
from check import Machine, ROOT, color

with tempfile.TemporaryDirectory() as temp:
    obj = Path(temp) / "test.o"
    rom = Path(temp) / "test.gba"
    subprocess.run(
        ["arm-none-eabi-as", "-mcpu=arm7tdmi", ROOT / "advance/sram-test.s", "-o", obj], check=True
    )
    subprocess.run(["arm-none-eabi-objcopy", "-j", ".text", "-O", "binary", obj, rom], check=True)
    files = {"/Data/Advance/Game.gba": rom.read_bytes()}


def boot():
    m = Machine("advance", files)
    m.ticks(6)
    return m


def check(m, expected):
    assert color(m.rgb(), 216, 90) == expected


red, green = (255, 0, 0), (0, 255, 0)
m = boot()
check(m, red)
m.ticks(3, (407, 192))
check(m, green)
m.ticks(1)
m.ticks(1, (413, 120))
m = boot()
check(m, green)
m.ticks(3, (366, 216))
check(m, red)
m.ticks(1)
m.ticks(1, (413, 120))
m = boot()
check(m, red)
latest = next(k for k, v in files.items() if k.endswith(".sav") and v[:4] == b"\x02\0\0\0")
files[latest] = files[latest][:41]
m = boot()
check(m, green)
print(
    "GBA cartridge SRAM persisted after two cold launches. A truncated newer save fell back to the older intact one."
)
