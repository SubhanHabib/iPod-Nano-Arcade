"""Package only the base-zero ARM ELFs emitted by the optional block compiler."""

from pathlib import Path
import struct
import subprocess


def pack(elf: Path, dest: Path):
    raw = elf.read_bytes()
    if raw[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", raw, 18)[0] != 40:
        raise ValueError("Expected a 32-bit little-endian ARM ELF")
    (headers,) = struct.unpack_from("<I", raw, 32)
    step, count = struct.unpack_from("<HH", raw, 46)
    sections = [
        struct.unpack_from("<10I", raw, headers + i * step) for i in range(count)
    ]
    allocated = [s for s in sections if s[2] & 2 and s[5]]
    if min(s[3] for s in allocated) or any(s[1] not in (1, 8) for s in allocated):
        raise ValueError("Unsupported section layout")
    image = bytearray(max(s[3] + s[5] for s in allocated if s[1] == 1))
    span = max(s[3] + s[5] for s in allocated)
    align = max(16, max(s[8] for s in allocated))
    if align > 32:
        raise ValueError("Invalid module alignment")
    for s in allocated:
        if s[1] == 1:
            image[s[3] : s[3] + s[5]] = raw[s[4] : s[4] + s[5]]
    offsets = []
    for s in sections:
        if s[1] != 9 or not sections[s[7]][2] & 2:
            continue
        for offset, info in struct.iter_unpack("<II", raw[s[4] : s[4] + s[5]]):
            kind = info & 255
            if kind == 2:
                offsets.append(offset)
            elif kind not in (3, 10, 28, 29, 30, 42):
                raise ValueError(f"Unsupported ARM relocation {kind}")
    offsets.sort()
    if len(offsets) != len(set(offsets)) or any(
        o % 4 or o > len(image) - 4 for o in offsets
    ):
        raise ValueError("Invalid module relocations")
    syms = subprocess.check_output(
        ["arm-none-eabi-nm", "-n", elf], text=True
    ).splitlines()
    (entry,) = [
        int(row.split()[0], 16) & ~1
        for row in syms
        if row.split()[1:] == ["T", "entry"]
    ]
    if entry >= len(image):
        raise ValueError("Invalid module entry")
    dest.write_bytes(
        struct.pack("<6I", 0x314C5248, entry, len(image), span, len(offsets), align)
        + image
        + struct.pack(f"<{len(offsets)}I", *offsets)
    )
