"""Turn the linked-position-independent MIPS text into a PS-X EXE."""

from pathlib import Path
from struct import pack_into
import sys

text = Path(sys.argv[1]).read_bytes()
text += bytes(-len(text) % 2048)
header = bytearray(2048)
header[:8] = b"PS-X EXE"
pack_into("<4I", header, 0x10, 0x80010000, 0, 0x80010000, len(text))
Path(sys.argv[2]).write_bytes(header + text)
