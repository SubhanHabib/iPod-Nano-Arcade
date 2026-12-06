"""The GL comparison uses the same module entry and integrity check as Arcade."""
import struct
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile

source, out = map(Path, sys.argv[1:])
data = bytearray((source / "ps1.hbapp").read_bytes())
with (source / "ps1.reloc.elf").open("rb") as f:
    table = ELFFile(f).get_section_by_name(".symtab")
    def addr(name):
        symbol, = table.get_symbol_by_name(name)
        return symbol["st_value"] & ~1
    assert struct.unpack_from("<2I", data) == (0x314c5248, addr("payload_entry"))
    struct.pack_into("<I", data, 4, addr("nano_arcade_entry"))
digest = 0x811c9dc5
for byte in data:
    digest = (digest ^ byte) * 0x01000193 & 0xffffffff
(out / "ps1.hbapp").write_bytes(data)
(out / "cores.h").write_text("#define GENESIS_HASH 0\n#define POCKET_HASH 0\n#define ADVANCE_HASH 0\n"
                             f"#define PS1_HASH 0x{digest:08x}u\n")
