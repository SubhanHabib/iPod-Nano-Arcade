"""Build a separate Arcade package using the experimental Advance module."""
from pathlib import Path
import os
import subprocess
import sys
from zipfile import ZipFile, ZIP_DEFLATED

here = Path(__file__).resolve().parent
arcade = here.parent
out = Path(sys.argv[1]).resolve()
launcher = out / 'arcade'
sdk = Path(os.environ.get('NANO_SDK', here.parents[3] / 'iPodNanoAndroid/.cache/nanoapps')).resolve()
sys.path.insert(0, str(sdk/'tools'))
from package_app import MANIFEST, manifest_for

def make(source, dest, *args):
    subprocess.run(['make','-C',str(source),f'BUILD={dest}',f'PYTHON={sys.executable}',*args],check=True)

make(here, out/'advance', 'NANO_GBA_JIT=1')
cores = [arcade.parent/'nano-genesis/build/nano_genesis.reloc.elf',arcade/'pocket/build/pocket.reloc.elf',
         out/'advance/advance.reloc.elf',arcade/'ps1/build/ps1.reloc.elf']
make(arcade/'arcade', launcher, 'CORES='+' '.join(map(str,cores)))
prefix = 'Apps/Arcade.nanoapp/'
with ZipFile(arcade/'build/NanoArcade.zip') as old, ZipFile(out/'NanoArcade.zip','w',ZIP_DEFLATED) as new:
    for name in ('genesis','pocket','ps1'):
        member = name+'.hbapp'
        if old.read(prefix+member) != (launcher/member).read_bytes():
            raise ValueError(f'{name} module does not match the baseline Arcade package')
    image = (launcher/'arcade.hbapp').read_bytes()
    manifest = old.read(prefix+'manifest.napp')
    changes = {prefix+'app.hbapp':image, prefix+'advance.hbapp':(launcher/'advance.hbapp').read_bytes(),
               prefix+'manifest.napp':manifest_for(manifest[MANIFEST.size:],image,old.read(prefix+'icon.bin'),MANIFEST.unpack_from(manifest)[4])}
    for name in old.namelist():
        new.writestr(name, changes[name] if name in changes else old.read(name))
print(out/'NanoArcade.zip')
