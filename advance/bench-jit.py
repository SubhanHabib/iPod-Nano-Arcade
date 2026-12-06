"""Replay the same GBA Sonic Green Hill input on the Nano ARM simulator."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import statistics
import struct
import sys
import time
from zipfile import ZipFile, ZIP_DEFLATED

from PIL import Image

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
from check import BASE, Machine

parser = argparse.ArgumentParser()
parser.add_argument('rom', type=Path)
parser.add_argument('artifacts', type=Path)
args = parser.parse_args()
out = args.artifacts.resolve()
rom = args.rom.read_bytes()
sys.path.insert(0, str(here.parents[3] / 'iPodNanoAndroid/.cache/nanoapps/tools'))
from package_app import MANIFEST, manifest_for
with ZipFile(here.parent / 'build/advance.zip') as old, ZipFile(out / 'advance.zip', 'w', ZIP_DEFLATED) as z:
    prefix = 'Advance.nanoapp/'
    image = (out / 'advance/advance.hbapp').read_bytes()
    icon = old.read(prefix+'icon.bin')
    manifest = old.read(prefix+'manifest.napp')
    z.writestr(prefix+'app.hbapp', image)
    z.writestr(prefix+'icon.bin', icon)
    z.writestr(prefix+'manifest.napp', manifest_for(manifest[MANIFEST.size:], image, icon, MANIFEST.unpack_from(manifest)[4]))
m = Machine('advance', {'/Data/Advance/Game.gba':rom}, largest_block=8<<20, artifacts=out)
def word(name):
    return int.from_bytes(m.u.mem_read(m.syms[name], 4), 'little')
def picture():
    return bytes(m.u.mem_read(m.syms['_ZL6screen'], 512*160))
def save_picture(raw, dest):
    pixels = [((p >> 11)*255//31, ((p >> 5)&63)*255//63, (p&31)*255//31)
              for y in range(160) for p, in struct.iter_unpack('<H',raw[y*512:y*512+480])]
    img = Image.new('RGB',(240,160))
    img.putdata(pixels)
    img.save(dest)
for t in range(1370):
    points = [(248,18)] if t % 110 in (70,71) else [(407,192)] if t % 110 in (90,91) else []
    m.ticks(1,*points)
m.ticks(400)
save_picture(picture(),out/'start.png')
ctx = m.u.context_save()
now = m.now
ram = [(a,bytes(m.u.mem_read(a,b-a+1))) for a,b,_ in m.u.mem_regions()]
def restore():
    for addr,data in ram:
        m.u.mem_write(addr,data)
    m.u.context_restore(ctx)
    m.now = now
def scene(mode):
    restore()
    m.u.mem_write(m.syms['nano_jit_on'],struct.pack('<I',mode))
    m.ticks(20,(71,196))
    before = word('nano_jit_instructions')
    pictures = sha256()
    last = picture()
    changed = 0
    elapsed = 0
    for _ in range(120):
        start = time.perf_counter()
        m.ticks(1,(71,196))
        elapsed += time.perf_counter()-start
        frame = picture()
        pictures.update(frame)
        changed += frame != last
        last = frame
    state = sha256()
    for name,length in [('_ZL8work_ram',0x40000),('_ZL9video_ram',0x20000),('internalRAM',0x8000),('_ZL3bus',0xc0)]:
        state.update(m.u.mem_read(m.syms[name],length))
    save_picture(last,out/f'end-{mode}.png')
    return dict(jit=bool(mode),seconds=elapsed,changed=changed,pictures=pictures.hexdigest(),state=state.hexdigest(),
                compiled_instructions_executed=word('nano_jit_instructions')-before)
rows=[]
for mode in (0,1,1,0):
    rows.append(scene(mode))
    print(rows[-1],flush=True)
assert len({(r['pictures'],r['state']) for r in rows})==1
assert all(r['compiled_instructions_executed']>0 for r in rows if r['jit'])
assert rows[0]['changed']>0
def median(mode):
    return statistics.median(r['seconds'] for r in rows if r['jit']==mode)
(out/'results.json').write_text(json.dumps(dict(rom_sha256=sha256(rom).hexdigest(),app_sha256=m.app_sha256,
    frames=120,warmup=20,runs=rows,off_seconds=median(False),on_seconds=median(True)),indent=2)+'\n')
