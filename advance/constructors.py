"""Include the C++ init array in HRL1 using the NanoApps loader's ABS32 rebase format."""

import struct
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

elf_path, original_path, output_path = map(Path, sys.argv[1:])
data = original_path.read_bytes()
magic, entry, size, span, count, align = struct.unpack_from("<6I", data)
image = bytearray(data[24 : 24 + size])
offsets = {r[0] for r in struct.iter_unpack("<I", data[24 + size :])}
assert len(offsets) == count and magic == 0x314C5248
with elf_path.open("rb") as f:
    elf = ELFFile(f)
    table = elf.get_section_by_name(".init_array")
    start = table["sh_addr"]
    raw = table.data()
    assert raw and start + len(raw) <= size and start % 4 == 0
    rel = elf.get_section_by_name(".rel.init_array")
    found = set()
    for r in rel.iter_relocations():
        ptr = r["r_offset"]
        assert r["r_info_type"] in (2, 38)  # ARM ABS32 / bare-metal TARGET1 absolute function pointer
        (dest,) = struct.unpack_from("<I", raw, ptr - start)
        assert dest & 1 and dest < size
        found.add(ptr)
    assert found == set(range(start, start + len(raw), 4))
    image[start : start + len(raw)] = raw
    offsets.update(found)
header = struct.pack("<6I", magic, entry, size, span, len(offsets), align)
output_path.write_bytes(header + image + b"".join(struct.pack("<I", p) for p in sorted(offsets)))
