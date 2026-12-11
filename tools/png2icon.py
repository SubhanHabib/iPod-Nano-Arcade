#!/usr/bin/env python3
"""Make an app icon.bin from a PNG the way NanoApps tools/build_apps.py does (one
SilverDB image blob: 32-byte header + 112x112 BGRA).
usage: png2icon.py <nanoapps dir> <icon.png> <icon.bin>"""
import sys, struct, tempfile
from pathlib import Path
nanoapps, png, out = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
sys.path.insert(0, str(nanoapps / 'tools'))
from build_apps import pack_silverdb, SIZE, FMT, ICON_BASE_ID
from PIL import Image
with tempfile.TemporaryDirectory() as td:
    src = Path(td) / 'src'; src.mkdir()
    Image.open(png).convert('RGBA').resize((SIZE, SIZE), Image.LANCZOS).save(src / f'{ICON_BASE_ID}_{FMT:04x}.png')
    db = Path(td) / 'icons.bin'
    with open(db, 'wb') as f: pack_silverdb(f, src)
    d = db.read_bytes()
ds = struct.unpack_from('<I', d, 4)[0]
off, ln = struct.unpack_from('<II', d, 28 + 4)
Path(out).write_bytes(d[ds + off:ds + off + ln])
print(out, ln, 'bytes')
