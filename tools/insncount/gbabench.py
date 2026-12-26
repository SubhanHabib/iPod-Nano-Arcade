#!/usr/bin/env python3
"""Instruction counts for the GBA core (gpSP) in NanoEmu on a made-up cartridge (gbabench.c, no game data).
Mode 1 is a tile game (4 backgrounds, 128 sprites, blending, sound); mode 2 is CPU bound.
  python3 tools/insncount/gbabench.py [--mode 1|2] [--build build-emu-saves] [--warm 20] [--span 10] [--tag base]
Needs tools/savetest/build.sh once and `make -C tools/insncount`. Output: build/insncount/gba-<tag>.{0,1,2}.txt"""
import argparse, os, subprocess, sys, tempfile, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE + '/../savetest']
import carts, run


def cart(mode):
    with tempfile.TemporaryDirectory() as d:
        ld = d + '/l.ld'; elf = d + '/g.elf'; out = d + '/g.bin'
        open(ld, 'w').write('SECTIONS{.t 0x08000000:{*(.start)*(.text*)*(.rodata*)} .b 0x03000000(NOLOAD):{*(.bss*)}}')
        subprocess.check_call(['arm-none-eabi-gcc', '-marm', '-mcpu=arm7tdmi', '-O2', '-ffreestanding', '-nostdlib', f'-DMODE={mode}', '-T', ld, HERE + '/gbabench.c', '-o', elf])
        subprocess.check_call(['arm-none-eabi-objcopy', '-O', 'binary', elf, out])
        b = open(out, 'rb').read()
    b = bytearray(b.ljust(0x20000, b'\0'))
    b[0xa0:0xac] = b'GBABENCH'.ljust(12, b'\0'); b[0xac:0xb0] = b'ZZZE'; b[0xb2] = 0x96
    b[0xbd] = (-(0x19 + sum(b[0xa0:0xbd]))) & 255
    return bytes(b)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--mode', type=int, default=1); ap.add_argument('--build', default='build-emu-saves')
    ap.add_argument('--warm', type=float, default=20); ap.add_argument('--span', type=float, default=10); ap.add_argument('--tag', default='base')
    a = ap.parse_args()
    game = '/Data/GBA/Bench.gba'; image = '/Apps/Data/Arcade/gba/game.bin'
    files = {game: cart(a.mode), '/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
             image: open(f'{run.D}/gba-nanoos/{a.build}/game.bin', 'rb').read(),
             '/Data/launch.txt': f'{image}\n{game}\n'.encode(), '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)}
    out = f'{run.ROOT}/build/insncount'; os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(f'gba-{a.tag}.'): os.unlink(f'{out}/{f}')
    os.environ['SAVETEST_QEMU_ARGS'] = f'-plugin {HERE}/insncount.dylib,out={out}/gba-{a.tag}'
    e = run.Emu('gbabench-' + a.tag, files)
    try:
        time.sleep(a.warm); open(f'{out}/gba-{a.tag}.dump', 'w').close(); time.sleep(1.5)
        e.shot('gba-' + a.tag)
        time.sleep(a.span); open(f'{out}/gba-{a.tag}.dump', 'w').close(); time.sleep(1)
    finally:
        e.quit()
    print(f'window {out}/gba-{a.tag}.1.txt')


if __name__ == '__main__':
    main()
