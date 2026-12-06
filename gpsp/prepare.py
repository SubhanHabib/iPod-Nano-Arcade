"""Prepare the pinned gpSP ARM backend in the trial build directory."""
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
root = here.parents[2]
source = root / ".deps/nano-gpsp"
dest = root / "build/nano-gpsp/src"
revision = "5819380c2ffb0900219d700a382ee68c464ebb99"
if not source.exists():
    subprocess.run(["git", "clone", "--no-checkout", "https://github.com/libretro/gpsp", str(source)], check=True)
    subprocess.run(["git", "-C", str(source), "checkout", "--detach", revision], check=True)
if subprocess.check_output(["git","-C",str(source),"rev-parse","HEAD"],text=True).strip() != revision:
    raise SystemExit("Select gpSP revision "+revision+" in "+str(source))
for f in [*source.glob("*.*"), *(source/"arm").glob("*")]:
    if not f.is_file(): continue
    t = dest/f.relative_to(source)
    t.parent.mkdir(parents=True,exist_ok=True)
    data=f.read_bytes()
    # Both cores share Arcade's existing raw layout: 128 KiB parallel backup
    # followed by 8 KiB serial EEPROM. Keep both even for ambiguous cartridges.
    if f.name in ("gba_memory.c", "gba_memory.h"):
        data = data.replace(b"gamepak_backup[1024 * 128]", b"gamepak_backup[0x22000]")
    if f.name == "gba_memory.c":
        data = data.replace(b"eeprom_address <<= 3;", b"eeprom_address = (eeprom_address & 1023u) << 3;")
        data = data.replace(b"gamepak_backup + eeprom_address", b"gamepak_backup + 0x20000 + eeprom_address")
        data = data.replace(b"gamepak_backup[eeprom_address", b"gamepak_backup[0x20000 + eeprom_address")
    if f.name == "cpu_threaded.c":
        data=b"extern void __clear_cache(void *, void *);\n"+data
    if f.name == "gpsp_config.h":
        data=data.replace(b"(1024 * 1024 * 2)",b"(256 * 1024)").replace(b"(1024 * 384)",b"(64 * 1024)")
    if f.name == "arm_stub.S":
        data=data.replace(b'.section .jit,"awx",%nobits',b'.section .bss.nano_gpsp_cache,"aw",%nobits')
    if not t.exists() or t.read_bytes()!=data: t.write_bytes(data)
for folder in ["libretro","bios"]:
    if not (dest/folder).exists(): (dest/folder).symlink_to(source/folder)
