"""Pack imported 64 KiB Crash pages for the Nano's filesystem."""
import argparse
from pathlib import Path
import zlib

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('source', type=Path)
parser.add_argument('output', type=Path)
args = parser.parse_args()
if args.output.exists():
    raise SystemExit('Choose a new output directory')
for level in sorted(args.source.iterdir()):
    if not level.is_dir():
        continue
    dest = args.output / level.name
    dest.mkdir(parents=True)
    for page in sorted(level.iterdir()):
        data = page.read_bytes()
        if page.name == 'nsd':
            (dest / page.name).write_bytes(data)
            continue
        if len(data) != 65536 or data[:2] != b'\x34\x12':
            raise ValueError(f'Invalid C1 page in {page}')
        packed = zlib.compress(data, 6)
        if len(packed) >= len(data):
            (dest / page.name).write_bytes(data)
        else:
            assert zlib.decompress(packed) == data
            (dest / (page.name + '.z')).write_bytes(packed)
