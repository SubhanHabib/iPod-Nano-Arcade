"""Package the isolated Advance module for the NanoApps simulator."""
from pathlib import Path
import sys
from zipfile import ZipFile, ZIP_DEFLATED

here = Path(__file__).resolve().parent
out = here.parents[2] / "build/nano-gpsp"
sys.path.insert(0, str(here.parents[3]/"iPodNanoAndroid/.cache/nanoapps/tools"))
from package_app import MANIFEST, manifest_for

with ZipFile(here.parent/"build/advance.zip") as baseline, ZipFile(out/"advance.zip","w",ZIP_DEFLATED) as z:
    prefix="Advance.nanoapp/"
    old=baseline.read(prefix+"manifest.napp")
    icon=baseline.read(prefix+"icon.bin")
    app=(out/"advance/advance.hbapp").read_bytes()
    z.writestr(prefix+"app.hbapp",app)
    z.writestr(prefix+"icon.bin",icon)
    z.writestr(prefix+"manifest.napp",manifest_for(old[MANIFEST.size:],app,icon,MANIFEST.unpack_from(old)[4]))
