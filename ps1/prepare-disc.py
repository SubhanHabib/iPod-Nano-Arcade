"""Prepare a single-track MODE2/2352 PlayStation disc in Data/PS1 for NanoApps."""

import argparse
import re
import struct
import tempfile
import zlib
from pathlib import Path

SECTOR = 2352
CHUNK = 256 * SECTOR


def track_path(cue):
    directives = []
    for line in cue.read_text(encoding="utf-8-sig").splitlines():
        fields = line.strip().split(None, 1)
        if fields and fields[0].upper() in {"FILE", "TRACK", "INDEX", "PREGAP", "POSTGAP"}:
            directives.append((fields[0].upper(), fields[1] if len(fields) > 1 else ""))
    if [key for key, _ in directives] != ["FILE", "TRACK", "INDEX"]:
        raise ValueError("Expected a single data file and track without additional gaps or indices")
    file = re.fullmatch(r'(?:"([^"]+)"|(\S+))\s+BINARY', directives[0][1], re.I)
    if (
        not file
        or directives[1][1].upper().split() != ["01", "MODE2/2352"]
        or directives[2][1].split() != ["01", "00:00:00"]
    ):
        raise ValueError("Expected one MODE2/2352 track at index 00:00:00")
    return cue.parent / (file[1] or file[2])


def disc_index(cue, staged=None):
    track = track_path(cue)
    size = track.stat().st_size
    if size % SECTOR or not 17 * SECTOR <= size <= 2048 * CHUNK:
        raise ValueError("Invalid raw track length")
    with track.open("rb") as disc:
        disc.seek(16 * SECTOR + 24)
        if disc.read(7) != b"\x01CD001\x01":
            raise ValueError("Missing MODE2 Form 1 ISO9660 primary volume")
        disc.seek(0)
        checks = []
        while data := disc.read(CHUNK):
            if staged is not None:
                (staged / f"{len(checks):04x}.bin").write_bytes(data)
            checks.append(zlib.crc32(data))
        if disc.tell() != size:
            raise OSError("Track length changed during conversion")
    return struct.pack("<8sII", b"NANOCD01", size, CHUNK) + struct.pack(f"<{len(checks)}I", *checks)


def prepare(cue, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists():
        raise FileExistsError(f"{dest} exists; choose a new output folder")
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        staged = Path(temp) / "PS1"
        staged.mkdir()
        index = disc_index(cue, staged)
        (staged / "disc.idx").write_bytes(index)
        staged.rename(dest)
    _, size, _ = struct.unpack_from("<8sII", index)
    print(f"{size // SECTOR:,} sectors, {(len(index) - 16) // 4:,} chunks at {dest}")



if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("cue", type=Path)
    p.add_argument("dest", type=Path)
    args = p.parse_args()
    prepare(args.cue, args.dest)
