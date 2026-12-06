"""Package the fixed entry points and bind their SDK checksums to Arcade."""
from pathlib import Path
import struct
import sys
from elftools.elf.elffile import ELFFile

output, *cores = map(Path, sys.argv[1:])

checksums = []
names = ["genesis", "pocket", "advance", "ps1", "picodrive"]
if len(cores) == 6:
    names.append("vba")
for name, elf in zip(names, cores, strict=True):
    payload = output / f"{name}.hbapp"
    # Start from the final package image, including Advance's C++ constructors.
    # Only the SDK entry offset differs between a standalone and a bundled core.
    data = bytearray(elf.with_suffix("").with_suffix(".hbapp").read_bytes())
    with elf.open("rb") as source:
        table = ELFFile(source).get_section_by_name(".symtab")
        def entry(name):
            symbol, = table.get_symbol_by_name(name)
            return symbol["st_value"] & ~1
        magic, standalone, image_size = struct.unpack_from("<3I", data)
        bundled = entry("nano_arcade_entry")
        if magic != 0x314c5248 or standalone != entry("payload_entry") or bundled >= image_size:
            raise ValueError(f"Executable and symbols disagree for {elf}")
    struct.pack_into("<I", data, 4, bundled)
    payload.write_bytes(data)
    digest = 0x811C9DC5
    for byte in data:
        digest = ((digest ^ byte) * 0x01000193) & 0xFFFFFFFF
    checksums.append(f"#define {name.upper()}_HASH 0x{digest:08x}u\n")
(output / "cores.h").write_text("".join(checksums))
