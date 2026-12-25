#!/usr/bin/env python3
"""Checks in NanoEmu that every console's in-game saves work, with test cartridges made here.

  tools/savetest/run.py [-j N] [case...]        (needs: tools/savetest/build.sh, once)

Each case starts a cartridge that adds one to a count in its save, waits until the core has written
the save to /Data/ArcadeSaves.bin by itself, presses Home, and lets the game start again: the count
must go on from there. Every case runs twice: from nothing, and with a save made by another emulator
beside the game (count 41, under the console's other file name where it has one).
"""
import argparse, json, os, shutil, socket, struct, subprocess, sys, time, zlib
from concurrent.futures import ThreadPoolExecutor
import carts

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE))
D = ROOT + '/.deps'; OUT = ROOT + '/build/savetest'
QEMU = os.environ.get('QEMU', ROOT + '/../arcade-incoming/emulator/dist/NanoEmu.app/Contents/MacOS/qemu-system-arm')
SLOTS, SLOT = 12, 0x24000


def at(size, pos=(0, 1), fill=0xff):
    def make(n):
        b = bytearray([fill]) * size
        b[pos[0]] = n; b[pos[1]] = 0x53
        return bytes(b)
    make.count = lambda b: b[pos[0]] if len(b) == size and b[pos[1]] == 0x53 else None
    return make


ps1_card = carts.ps1_card
ps1_card.count = lambda b: b[0x2000] if len(b) == 0x20000 and b[:2] == b'MC' and b[0x2001] == 0x53 else None


# case: core folder, cartridge, game path, save written, save another emulator left, its layout
CASES = {
    'gb':   ('gb', carts.gb, '/Data/GameBoy/Save test.gb', '.sav', '.sav', at(0x2000)),
    'nes':  ('nes', carts.nes, '/Data/NES/Save test.nes', '.sav', '.srm', at(0x2000)),
    'snes': ('snes', carts.snes, '/Data/SNES/Save test.sfc', '.srm', '.sav', at(0x2000)),
    'md':   ('genesis', carts.md, '/Data/Genesis/Save test.md', '.srm', '.srm', at(0x4000, (1, 3))),
    'sms':  ('sms', carts.sms, '/Data/MasterSystem/Save test.sms', '.srm', '.sav', at(0x8000)),
    'gg':   ('sms:-gg', carts.sms, '/Data/GameGear/Save test.gg', '.srm', '.sav', at(0x8000)),
    'gba-sram':   ('gba', lambda: carts.gba(1), '/Data/GBA/Save test.gba', '.sav', '.srm', at(0x8000)),
    'gba-flash':  ('gba', lambda: carts.gba(2), '/Data/GBA/Save test.gba', '.sav', '.sav', at(0x20000)),
    'gba-eeprom': ('gba', lambda: carts.gba(3), '/Data/GBA/Save test.gba', '.sav', '.sav', at(0x2000)),
    'n64-eeprom': ('n64-mupen', lambda: carts.n64('eep'), '/Data/N64/Save test.z64', '.eep', '.eep', at(0x800)),
    'n64-sram':   ('n64-mupen', lambda: carts.n64('sra'), '/Data/N64/Save test.z64', '.sra', '.sra', at(0x8000, (3, 2))),
    'n64-flash':  ('n64-mupen', lambda: carts.n64('fla'), '/Data/N64/Save test.z64', '.fla', '.fla', at(0x20000, (3, 2))),
    'n64-pak':    ('n64-mupen', lambda: carts.n64('mpk'), '/Data/N64/Save test.z64', '.mpk', '.mpk', at(0x8000, (0x500, 0x501))),
    'ps1':        ('ps1-gpu', lambda: carts.ps1('/Data/PS1/Save test (Disc 1)'), '/Data/PS1/Save test (Disc 1).cue', '.mcr', '.mcr',
                   ps1_card, {'stem': '/Data/PS1/Save test'}),
}


def newest(img, path):
    """The newest whole save of path in the holding file (nano_saves.h)."""
    best = None
    for s in range(SLOTS):
        h = img[s * SLOT:s * SLOT + 4096]
        magic, seq, size, crc = struct.unpack_from('<4sIII', h)
        if magic != b'ASV1' or h[HEAD_PATH:HEAD_PATH + 256].split(b'\0')[0].decode() != path:
            continue
        data = img[s * SLOT + 4096:s * SLOT + 4096 + size]
        if zlib.crc32(data) == crc and (best is None or seq > best[0]):
            best = (seq, data)
    return best and best[1]


HEAD_PATH = 16 + 12 + 32


class Emu:
    def __init__(self, name, files):
        self.dir = f'{OUT}/{name}'
        shutil.rmtree(self.dir, ignore_errors=True)
        for p, data in files.items():
            os.makedirs(os.path.dirname(self.dir + '/root' + p), exist_ok=True)
            open(self.dir + '/root' + p, 'wb').write(data)
        for d in ('files', 'state', 'screens'):
            os.makedirs(f'{self.dir}/{d}')
        subprocess.check_output([sys.executable, ROOT + '/tools/emu-files.py', self.dir + '/root', '-o', self.dir + '/files'])
        t = open(self.dir + '/files/nemu.bin', 'rb').read()
        n, self.log = struct.unpack_from('<II', t, 4)
        self.at = {t[16 + 128 * i:136 + 128 * i].split(b'\0')[0].decode(): struct.unpack_from('<II', t, 136 + 128 * i) for i in range(n)}
        sock = f'/tmp/savetest-{os.getpid()}-{name}'          # a socket's path must be short
        args = [QEMU, '-M', f'nano7,bootrom=/dev/null,entry=0x08000000,extra-dram=2,state-dir={self.dir}/state,screens-dir={self.dir}/screens',
                '-device', f'loader,file={ROOT}/build/emu-stable/kernel-src/build/kernel.bin,addr=0x08000000,force-raw=on']
        for l in open(self.dir + '/files/load-args'):
            args += ['-device', l.strip()]
        args += ['-display', 'none', '-serial', 'none', '-monitor', 'none', '-qmp', f'unix:{sock},server,nowait']
        args += __import__('shlex').split(os.environ.get('SAVETEST_QEMU_ARGS', ''))   # e.g. -plugin tools/insncount/insncount.dylib,out=...
        self.p = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=open(self.dir + '/qemu.log', 'w'))
        self.s = socket.socket(socket.AF_UNIX)
        for _ in range(200):
            try:
                self.s.connect(sock); break
            except OSError:
                time.sleep(0.05)
        os.unlink(sock)
        self.f = self.s.makefile('rw'); self.f.readline(); self.qmp('qmp_capabilities')

    def qmp(self, cmd, **a):
        self.f.write(json.dumps({'execute': cmd, 'arguments': a}) + '\n'); self.f.flush()
        while True:
            r = json.loads(self.f.readline())
            if 'return' in r or 'error' in r:
                return r

    def mem(self, off, n):
        p = self.dir + '/mem'
        self.qmp('pmemsave', val=0x0c000000 + off, size=n, filename=p)
        return open(p, 'rb').read()

    def store(self, path):
        return newest(self.mem(*self.at['/Data/ArcadeSaves.bin']), path)

    def home(self):
        self.qmp('human-monitor-command', **{'command-line': 'sendkey h ' + os.environ.get('SAVETEST_HOME_MS', '800')})

    def shot(self, name):
        self.qmp('screendump', filename=f'{self.dir}/{name}.ppm'); time.sleep(0.3)

    def opened(self):
        n = struct.unpack('<I', self.mem(self.log, 4))[0]
        return self.mem(self.log + 4, n).decode(errors='replace') if n else ''

    def quit(self):
        try:
            self.qmp('quit')
        except (OSError, ValueError):
            pass
        try:
            self.p.wait(5)
        except subprocess.TimeoutExpired:
            self.p.kill()


def run(case, seeded, wait):
    core, cart, game, ext, other, layout = CASES[case][:6]
    core, _, suffix = core.partition(':')
    extra = CASES[case][6] if len(CASES[case]) > 6 else {}
    image = f'/Apps/Data/Arcade/{core}/game.bin'
    stem = extra.get('stem', os.path.splitext(game)[0])
    rom = cart()
    files = dict(rom) if isinstance(rom, dict) else {game: rom}
    files.update({
        '/Apps/Data/Arcade/game.bin': open(HERE + '/fe/build/game.bin', 'rb').read(),
        image: open(f'{D}/{core}-nanoos/build-emu-saves{suffix}/game.bin', 'rb').read(),
        '/Data/launch.txt': f'{image}\n{game}\n'.encode(),
        '/Data/ArcadeSaves.bin': bytes(SLOTS * SLOT)})
    want, save = 1, stem + ext
    if seeded:
        want, save = 42, stem + other
        files[save] = layout(41)
    name = case + ('-seeded' if seeded else '')
    e = Emu(name, files)
    t0 = time.time(); took = []
    try:
        for n in (want, want + 1):
            end = time.time() + wait
            while True:
                got = e.store(save)
                if got is not None and layout.count(got) == n:
                    break
                if time.time() > end:
                    e.shot('fail')
                    return name, f'FAIL: count {n} never saved to {save}; there: ' + \
                        (f'{len(got)} bytes, starts {got[:8].hex()}' if got else 'nothing') + '\n' + e.opened()[-600:]
                time.sleep(0.5)
            took.append(f'{time.time() - t0:.0f}s')
            if n == want:
                e.shot('saved'); e.home()
        return name, f'ok ({len(got)} bytes to {save}, {" ".join(took)})'
    finally:
        e.quit()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('-j', type=int, default=5); ap.add_argument('--wait', type=float, default=40); ap.add_argument('cases', nargs='*')
    a = ap.parse_args()
    jobs = [(c, s) for c in (a.cases or CASES) for s in (False, True)]
    bad = 0
    with ThreadPoolExecutor(a.j) as ex:
        for name, r in ex.map(lambda j: run(*j, a.wait), jobs):
            print(f'{name:18} {r}', flush=True); bad += not r.startswith('ok')
    sys.exit(bad and f'savetest: {bad} failed' or 0)


if __name__ == '__main__':
    main()
