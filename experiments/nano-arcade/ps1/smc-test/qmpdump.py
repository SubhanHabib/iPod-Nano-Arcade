"""qmpdump.py SOCK OUT [LOG_OFF]: after a smc-test run, save the core's report (OUT), read the
PS1 RAM results of the test program (0x80030000) and print them, then quit QEMU.
LOG_OFF: also save the emulator file table's open log (OUT.openlog)."""
import json, socket, sys, re, time
sock, out = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX); s.connect(sock); f = s.makefile('rw')
def rd():
    while True:
        m = json.loads(f.readline())
        if 'event' not in m: return m
rd()
def cmd(c, a=None):
    f.write(json.dumps({'execute': c, **({'arguments': a} if a else {})}) + '\n'); f.flush(); return rd()
cmd('qmp_capabilities')
print(cmd('pmemsave', {'val': 0x0ba00000, 'size': 0x4400, 'filename': out}))
time.sleep(0.5)
t = open(out, 'rb').read().decode('latin1')
m = re.search(r'Mapped \(RAM[^\n]*\n(0x[0-9a-f]+)/', t)
if m:
    base = int(m.group(1), 16)
    print(cmd('pmemsave', {'val': base + 0x30000, 'size': 0x100, 'filename': out + '.ram'}))
    time.sleep(0.5)
    import struct
    r = open(out + '.ram', 'rb').read()
    w = struct.unpack('<64I', r)
    print('RAMBASE %x IRQCNT %d RICAUSE %08x RIEPC %08x done %08x s0 %d s1 %d' % (base, w[0], w[1], w[2], w[16], w[17], w[18]))
    print('bars', ' '.join('%d:%s' % (i, {0x101: 'PASS', 0x100: 'FAIL'}.get(w[4 + i], hex(w[4 + i]))) for i in range(1, 7)))
if len(sys.argv) > 3:
    lo = int(sys.argv[3]); print(cmd('pmemsave', {'val': 0x0c000000 + lo, 'size': 65536, 'filename': out + '.openlog'}))
    time.sleep(0.5)
cmd('quit')
