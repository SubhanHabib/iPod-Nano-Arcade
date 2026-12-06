"""Stage the native GL surface with its own NanoApps GL manifest."""
from pathlib import Path
import shutil
import sys
import tempfile
import zipfile
import struct

here = Path(__file__).resolve().parent
root = here.parents[2]
out = Path(sys.argv[1]).resolve() if sys.argv[1:] else root / "build/nano-c1-full/compiled"
sdk = root.parent / "iPodNanoAndroid/.cache/nanoapps"
with tempfile.TemporaryDirectory() as temp:
    stage = Path(temp)
    tools = stage / "tools"
    tools.mkdir()
    for source in (sdk / "tools").glob("*.py"):
        shutil.copyfile(source, tools / source.name)
    for dep in ("dependencies", "hb_silverdb.bin"):
        (tools / dep).symlink_to(sdk / "tools" / dep)
    (stage / "sdk").symlink_to(sdk / "sdk")
    app = stage / "apps/crash"
    app.mkdir(parents=True)
    (app / "Info.plist").symlink_to(here / "Info.plist")
    (app / "build").symlink_to(out / "crash")
    sys.path.insert(0, str(tools))
    from package_app import package_app, MANIFEST
    package_app("crash", out / "crash.zip")
with zipfile.ZipFile(out / "crash.zip") as archive:
    manifest = archive.read("Native Crash.nanoapp/manifest.napp")
    assert struct.unpack_from("<4sHH", manifest, MANIFEST.size) == (b"HBAP", 1, 2)
