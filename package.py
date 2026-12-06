"""Build one installable Arcade icon and the development packages for each core."""

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

root = Path(__file__).resolve().parent
project = root.parents[1]
sdk = Path(os.environ.get("NANO_SDK", project.parent / "iPodNanoAndroid/.cache/nanoapps")).resolve()
out = root / "build"
out.mkdir(exist_ok=True)
selected = sys.argv[1:] or ["pocket", "advance", "ps1", "arcade"]
assert all(name in ("pocket", "advance", "ps1", "arcade", "picodrive", "n64", "crash", "beach-test", "pocket-test") for name in selected)
if "arcade" in selected:
    subprocess.run(["make", "-C", str(root / "arcade"), f"PYTHON={sys.executable}"], check=True)
with tempfile.TemporaryDirectory() as tmp:
    stage = Path(tmp)
    tools = stage / "tools"
    tools.mkdir()
    for source in (sdk / "tools").glob("*.py"):
        shutil.copyfile(source, tools / source.name)
    for dep in ["dependencies", "hb_silverdb.bin"]:
        (tools / dep).symlink_to(sdk / "tools" / dep)
    (stage / "sdk").symlink_to(sdk / "sdk")
    (stage / "apps").mkdir()
    sys.path.insert(0, str(tools))
    from package_app import package_app

    for name in selected:
        (stage / "apps" / name).symlink_to(root / name)
        package_app(name, out / (name + ".zip"))
if not sys.argv[1:]:
    with tempfile.TemporaryDirectory(dir=out) as temp:
        pending = Path(temp) / "NanoArcade.zip"
        with zipfile.ZipFile(pending, "w", zipfile.ZIP_DEFLATED) as bundle:
            with zipfile.ZipFile(out / "arcade.zip") as source:
                for path in source.namelist():
                    bundle.writestr("Apps/" + path, source.read(path))
            for core in ("genesis", "pocket", "advance", "ps1", "picodrive", "vba"):
                bundle.write(root / "arcade/build" / (core + ".hbapp"), f"Apps/Arcade.nanoapp/{core}.hbapp")
            for path in ("Genesis", "Pocket", "Advance", "PS1"):
                bundle.writestr(f"Data/{path}/", b"")
            bundle.write(root / "README.md", "README.md")
            bundle.write(root / "prepare-library.py", "prepare-library.py")
            bundle.write(root / "ps1/prepare-disc.py", "prepare-disc.py")
            for name in ("compile-disc.py", "pack-elf.py", "profiles.json", "block-runtime.h", "cpu-view.h", "pack.h"):
                bundle.write(root / "ps1/native" / name, "Native/" + name)
            for file, name in [
                (project / "THIRD_PARTY.txt", "Xteink"),
                (project / "lib/Gwenesis/LICENSE", "Gwenesis"),
                (project / "examples/Pong-LICENSE.txt", "Pong"),
                (project / ".deps/walnut-cgb/examples/sdl2/minigb_apu/LICENSE", "MiniGB-APU"),
                (project / ".deps/walnut-cgb/LICENSE", "Walnut-CGB"),
                (project / "experiments/gba/44vba/LICENSE", "44VBA"),
                (project / ".deps/nano-gpsp/COPYING", "gpSP"),
                (project / ".deps/nano-psxe/LICENSE", "PSXE"),
                (project / ".deps/nano-pcsx/COPYING", "PCSX-ReARMed"),
                (project / ".deps/nano-pcsx/AUTHORS", "PCSX-ReARMed-Authors"),
                (project / ".deps/nano-newlib/usr/share/doc/libnewlib-dev/copyright", "Newlib"),
                (root / "ps1/retail/third-party.txt", "Miniz-and-Libretro"),
                (project / ".deps/nano-openlibm/LICENSE.md", "OpenLibm"),
                (project / ".deps/nano-picodrive/COPYING", "PicoDrive"),
                (project / ".deps/nano-picodrive/AUTHORS", "PicoDrive-Authors"),
                (project / ".deps/nano-picodrive/cpu/cyclone/License.txt", "Cyclone"),
                (project / ".deps/nano-picodrive/cpu/cyclone/License-GPLv2.txt", "Cyclone-GPLv2"),
                (root / "picodrive/DrZ80-LICENSE.txt", "DrZ80"),
            ]:
                bundle.write(file, "Licences/" + name + ".txt")
        pending.replace(out / "NanoArcade.zip")
    print(out / "NanoArcade.zip")
