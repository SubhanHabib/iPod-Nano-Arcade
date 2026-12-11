# Builds the test disc for smc.s (see run.sh): PS-X EXE, a minimal ISO9660, MODE2/2352 bin + cue.
# mkdisc.py TEXT SERIAL OUTDIR
import os, struct, sys, shutil
text, serial, out = sys.argv[1], sys.argv[2], sys.argv[3]   # serial like SCUS_941.94
code = open(text, 'rb').read()
code += b'\0' * (-len(code) % 2048)
hdr = bytearray(2048)
hdr[0:8] = b'PS-X EXE'
struct.pack_into('<IIII', hdr, 0x10, 0x80010000, 0, 0x80010000, len(code))
struct.pack_into('<II', hdr, 0x30, 0x801fff00, 0)
hdr[0x4c:0x4c+46] = b'Sony Computer Entertainment Inc. for North America area'[:46]
tree = out + '/tree'
shutil.rmtree(out, ignore_errors=True); os.makedirs(tree)
open(tree + '/' + serial, 'wb').write(bytes(hdr) + code)
open(tree + '/SYSTEM.CNF', 'wb').write(('BOOT = cdrom:\\%s;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n' % serial).encode())
def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)
def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)
def rec(name, ext, size, flags):
    r = bytes([0, 0]) + both32(ext) + both32(size) + bytes(7) + bytes([flags, 0, 0]) + both16(1) + bytes([len(name)]) + name
    if len(r) % 2: r += b'\0'
    return bytes([len(r)]) + r[1:]
files = [(serial + ';1').encode(), b'SYSTEM.CNF;1']
blobs = [open(tree + '/' + serial, 'rb').read(), open(tree + '/SYSTEM.CNF', 'rb').read()]
lba = 21; ents = []
for nm, b in zip(files, blobs):
    ents.append((nm, lba, len(b))); lba += (len(b) + 2047) // 2048
root = rec(b'\0', 20, 2048, 2) + rec(b'\1', 20, 2048, 2)
for nm, e, sz in ents: root += rec(nm, e, sz, 0)
n = max(lba, 300)
data = bytearray(n * 2048)
pvd = bytearray(2048)
pvd[0:7] = b'\x01CD001\x01'
pvd[8:40] = b'PLAYSTATION'.ljust(32)
pvd[40:72] = b'SMCTEST'.ljust(32)
pvd[80:88] = both32(n); pvd[120:124] = both16(1); pvd[124:128] = both16(1); pvd[128:132] = both16(2048)
pt = bytes([1, 0]) + struct.pack('<I', 20) + struct.pack('<H', 1) + b'\0\0'
ptm = bytes([1, 0]) + struct.pack('>I', 20) + struct.pack('>H', 1) + b'\0\0'
pvd[132:140] = both32(len(pt)); pvd[140:144] = struct.pack('<I', 18); pvd[148:152] = struct.pack('>I', 19)
pvd[156:190] = rec(b'\0', 20, 2048, 2)
pvd[881] = 1
data[16*2048:17*2048] = pvd
data[17*2048:17*2048+7] = b'\xffCD001\x01'
data[18*2048:18*2048+len(pt)] = pt
data[19*2048:19*2048+len(ptm)] = ptm
data[20*2048:20*2048+len(root)] = root
for (nm, e, sz), b in zip(ents, blobs): data[e*2048:e*2048+len(b)] = b
def bcd(v): return ((v // 10) << 4) | (v % 10)
raw = bytearray()
for i in range(n):
    lba = i + 150
    m, s, f = lba // 4500, (lba // 75) % 60, lba % 75
    raw += b'\x00' + b'\xff' * 10 + b'\x00' + bytes([bcd(m), bcd(s), bcd(f), 2])
    raw += b'\x00\x00\x08\x00\x00\x00\x08\x00' + data[i*2048:(i+1)*2048] + b'\0' * 280
open(out + '/smc.bin', 'wb').write(raw)
open(out + '/smc.cue', 'w').write('FILE "smc.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
shutil.rmtree(tree)
print(out, n, 'sectors')
