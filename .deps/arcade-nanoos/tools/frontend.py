"""Mark a packed game.bin as a front end: ngame_hdr.rsv (offset 28) = 'FRNT' (0x544e5246).
The CRC covers [32, size), so the header word can be set after mkgame.py."""
import struct, sys
p = sys.argv[1]
d = bytearray(open(p, "rb").read())
struct.pack_into("<I", d, 28, 0x544e5246)
open(p, "wb").write(d)
print(p, "rsv=FRNT")
