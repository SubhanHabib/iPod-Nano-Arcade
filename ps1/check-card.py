"""Exercise a normal emulated card-sector write, flush, cold boot, and recovery."""
import runpy
import struct
import sys
from functools import reduce
from operator import xor
from pathlib import Path

api = runpy.run_path(str(Path(__file__).with_name('check-retail.py')))
files = api['DiscFiles'](Path(sys.argv[1]))

def boot():
    m = api['Machine']('ps1', files, largest_block=4 << 20, heap_blocks=[2 << 20, 1 << 20, 512 << 10, 512 << 10])
    assert m.u.mem_read(m.syms['McdDisable'], 2) == b'\x00\x01'
    return m

sector = 100
def write_sector(m, data):
    m.call(m.syms['sioWriteCtrl16'], 0)
    m.call(m.syms['sioWriteCtrl16'], 2)
    packet = [0x81, 0x57, 0, 0, 0, sector, *data, reduce(xor, data, sector), 0, 0, 0]
    responses = []
    for byte in packet:
        m.call(m.syms['sioWrite8'], byte)
        responses.append(m.call(m.syms['sioRead8']) & 255)
    assert responses[-3:] == [0x5c, 0x5d, 0x47] and responses[2:4] == [0x5a, 0x5d]
    m.call(m.syms['sioWriteCtrl16'], 0)
    assert m.u.mem_read(m.syms['Mcd1Data'] + sector*128, 128) == data

def read_sector(m):
    m.call(m.syms['sioWriteCtrl16'], 0)
    m.call(m.syms['sioWriteCtrl16'], 2)
    replies = []
    for byte in [0x81, 0x52, 0, 0, 0, sector] + [0]*134:
        m.call(m.syms['sioWrite8'], byte)
        replies.append(m.call(m.syms['sioRead8']) & 255)
    assert replies[-1] == 0x47
    return bytes(replies[10:138])

m = boot()
first = bytes(range(128)); second = bytes(reversed(first))
write_sector(m, first)
m.now = 1100000
api['touch'](m)
assert len(files.saves) == 1
m = boot()
assert read_sector(m) == first
write_sector(m, second)
m.call(m.syms['retail_close_card'])
assert len(files.saves) == 2
m = boot()
assert read_sector(m) == second
newest = next(path for path, data in files.saves.items() if struct.unpack_from('<I',data)[0] == 2)
files.saves[newest] = files.saves[newest][:96]
m = boot()
assert read_sector(m) == first
print('PS1 slot 1: serial sector writes and reads, timed and exit saves, two cold boots, truncated-newest fallback passed')
