"""Extract C1 level directories and individual 64 KiB pages from the owner's PAL disc."""

import argparse
import hashlib
from pathlib import Path
import re
import struct
import sys

def normalize_directory(nsd, lid, pages):
    """The Cave directory stores its level descriptor in a type-6 NSF entry."""
    entries, = struct.unpack_from('<I', nsd, 0x404)
    if len(nsd) != 0x408 + 8*entries:
        return nsd
    descriptors = []
    for raw in pages:
        _, kind, _, count = struct.unpack_from('<HHII', raw)
        if kind != 0:
            continue
        for i in range(count):
            offset, = struct.unpack_from('<I', raw, 16+i*4)
            magic, eid, kind, n = struct.unpack_from('<4I', raw, offset)
            if magic != 0x100ffff or kind != 6 or n != 1:
                continue
            start, end = struct.unpack_from('<2I', raw, offset+16)
            descriptor = raw[offset+start:offset+end]
            if len(descriptor) >= 280 and struct.unpack_from('<2I',descriptor) == (1,lid):
                descriptors.append((eid,descriptor))
    if len(descriptors) != 1:
        raise ValueError(f'Expected one level descriptor for {lid:02x}')
    eid, descriptor = descriptors[0]
    header = bytearray(0x520)
    header[:0x408] = nsd[:0x408]
    struct.pack_into('<I',header,0x408,eid)
    return header + nsd[0x408:] + descriptor


p = argparse.ArgumentParser(description=__doc__)
p.add_argument("cue", type=Path)
p.add_argument("data", type=Path, help="destination Data/Crash directory")
args = p.parse_args()
root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root / ".deps/mgs-native/port"))
from extract_disc import Disc

cue = args.cue.read_text().strip()
m = re.fullmatch(
    r'FILE "([^"\n]+)" BINARY\s+TRACK 01 MODE2/2352\s+INDEX 01 00:00:00', cue, re.I
)
if not m:
    sys.exit("Expected a single MODE2/2352 PAL data track")
track = args.cue.parent / m[1]
with track.open("rb") as f:
    h = hashlib.sha256()
    for chunk in iter(lambda: f.read(1 << 20), b""):
        h.update(chunk)
if h.hexdigest() != "5ce711e16fdc01fe7796d0b9a56a3cf57ee1b89338784024f6a884ae847ff4c0":
    sys.exit("Disc differs from the supported SCES-00344 pressing")
disc = Disc(track)
pvd = disc.sector(16)


def entries(lba, size):
    return {n: (l, s) for n, l, s, _ in disc.listdir(lba, size)}


top = entries(
    struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0]
)
assert "SCES_003.44" in top
for group in sorted(n for n in top if re.fullmatch(r"S[0-9A-F]", n)):
    files = entries(*top[group])
    for name, (lba, size) in sorted(files.items()):
        if not name.endswith(".NSD"):
            continue
        nsd = disc.read(lba, size)
        lid = int(name[1:8], 16)
        count = struct.unpack_from("<I", nsd, 0x400)[0]
        offset = struct.unpack_from("<I", nsd, 0x418)[0]
        base, length = files[name[:-3] + "NSF"]
        # On this PAL pressing S0000004.NSF contains only the unpacked pages.
        # The other extents may start with a second, compressed page set.
        if length == count * 65536:
            offset = 0
        if offset * 2048 + count * 65536 != length:
            sys.exit(f"Bad level extent for {name}")
        dest = args.data / f"{lid:02x}"
        dest.mkdir(parents=True, exist_ok=True)
        legacy_pages = []
        legacy = len(nsd) == 0x408 + 8 * struct.unpack_from("<I", nsd, 0x404)[0]
        for i in range(count):
            page = disc.read(base + offset + i * 32, 65536)
            if len(page) != 65536 or page[:2] != b"\x34\x12":
                sys.exit(f"Invalid unpacked page {i} in {name}")
            (dest / f"{i:02x}").write_bytes(page)
            if legacy:
                legacy_pages.append(page)
        (dest / "nsd").write_bytes(normalize_directory(nsd, lid, legacy_pages))
        print(f"{lid:02x}: {count} pages")
disc.fh.close()
