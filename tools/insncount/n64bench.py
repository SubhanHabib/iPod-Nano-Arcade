#!/usr/bin/env python3
"""Instruction counts for the N64 core in NanoEmu on a made-up RDP scene (no game data).

A tiny cartridge copies an RDP command list from the ROM to RAM and hands it to the RDP (DPC registers) once per
frame: a fill clear, shaded and flat triangles, fill rectangles and textured rectangles from a 16 bit texture. No RSP
microcode is involved (there is none to use without a game), so what the RSP/HLE and the audio ucode cost is NOT in
here. The executed instructions of a window after a warm-up go through report.py.

  python3 tools/insncount/n64bench.py [--build build-emu-saves] [--warm 25] [--span 15] [--tag base]"""
import argparse, os, random, struct, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE + '/../savetest']
import carts, run

LIST_ROM = 0x1000
LIST_RAM = 0x300000
FB = 0x200000


def fx(v, frac): return int(round(v * (1 << frac)))


def tri(r, kind, area=40):
    """Edge coefficients (and the shade block for kind 'shade') of a random triangle on a 320x240 picture."""
    while True:
        x0, y0 = r.uniform(10, 300), r.uniform(10, 220)
        v = sorted([(x0, y0), (x0 + r.uniform(-area, area), y0 + r.uniform(4, area)), (x0 + r.uniform(-area, area), y0 + r.uniform(4, area))], key=lambda p: p[1])
        (xh, yh), (xm, ym), (xl, yl) = v
        if yl - yh > 3 and ym > yh and yl > ym: break
    dxh = (xl - xh) / (yl - yh); dxm = (xm - xh) / (ym - yh); dxl = (xl - xm) / (yl - ym)
    flip = 1 if xh + dxh * (ym - yh) < xm else 0            # the major edge is on the left when the middle vertex is to its right
    u = lambda x, f=16: fx(x, f) & 0xffffffff
    w = [(0x08 if kind == 'flat' else 0x0c) << 24 | flip << 23 | (fx(yl, 2) & 0x3fff), (fx(ym, 2) & 0x3fff) << 16 | (fx(yh, 2) & 0x3fff),
         u(xm), u(dxl), u(xh), u(dxh), u(xh), u(dxm)]
    if kind == 'shade':
        c = [r.randrange(40, 255) for _ in range(3)]
        d = [[r.randrange(-0x2000, 0x2000) & 0xffff for _ in range(4)] for _ in range(2)]        # per pixel across / down, fraction parts
        hi = lambda a, b: a << 16 | b
        w += [hi(c[0], c[1]), hi(c[2], 255), 0, 0,                          # R G / B A, DrDx DgDx / DbDx DaDx (integer parts)
              0x8000_8000, 0x8000_0000, hi(d[0][0], d[0][1]), hi(d[0][2], 0),  # fractions
              0, 0, 0, 0,                                                  # DrDe.. / DrDy.. integer parts
              0, 0, hi(d[1][0], d[1][1]), hi(d[1][2], 0)]
    return w


def lst(seed=5):
    r = random.Random(seed)
    w = [0x3f100000 | 319, FB,                                  # color image: RGBA16, width 320
         0x2d000000, 320 * 4 << 12 | 240 * 4,                   # scissor
         0x2f300000, 0x00000000,                                # fill mode
         0x37000000, 0x0e0f0e0f,                                # fill colour
         0x36000000 | (319 * 4) << 12 | 239 * 4, 0]             # clear
    w += [0x2f800000, 0x0f0a4000,                               # 1 cycle, opaque
          0x3cffffff, 0xfffe793c]                               # combine: shade
    for _ in range(60): w += tri(r, 'shade', 30)
    w += [0x3cffffff, 0xfffcf238, 0x3a000000, 0xff8040ff]       # combine: primitive colour; prim colour
    for _ in range(40): w += tri(r, 'flat', 30)
    w += [0x37000000, 0xf801f801, 0x2f300000, 0]
    for i in range(20):
        x, y = r.randrange(0, 290), r.randrange(0, 210)
        w += [0x36000000 | (x + 24) * 4 << 12 | (y + 16) * 4, x * 4 << 12 | y * 4]
    w += [0x29000000, 0]                                        # sync full
    return w


CART = '''
    lui $s2, 0xa440
    li $t0, 0x3202
    sw $t0, 0($s2)
    lui $t0, 0x0020
    sw $t0, 4($s2)
    li $t0, 320
    sw $t0, 8($s2)
    li $t0, 2
    sw $t0, 12($s2)
    lui $t0, 0x03e5
    ori $t0, $t0, 0x2239
    sw $t0, 20($s2)
    li $t0, 0x20d
    sw $t0, 24($s2)
    li $t0, 0xc15
    sw $t0, 28($s2)
    lui $t0, 0x0c15
    ori $t0, $t0, 0x0c15
    sw $t0, 32($s2)
    lui $t0, 0x006c
    ori $t0, $t0, 0x02ec
    sw $t0, 36($s2)
    lui $t0, 0x0025
    ori $t0, $t0, 0x01ff
    sw $t0, 40($s2)
    lui $t0, 0x000e
    ori $t0, $t0, 0x0204
    sw $t0, 44($s2)
    li $t0, 0x200
    sw $t0, 48($s2)
    li $t0, 0x400
    sw $t0, 52($s2)
    lui $t0, 0xa460                # PI: ROM list -> RAM
    lui $t1, 0x0030
    sw $t1, 0($t0)
    lui $t1, 0x1000
    ori $t1, $t1, {rom}
    sw $t1, 4($t0)
    li $t1, {n}
    sw $t1, 12($t0)
1:  lw $t1, 16($t0)
    andi $t1, $t1, 3
    bnez $t1, 1b
    nop
    lui $s3, 0xa410                # DPC
loop:
    lui $t1, 0x0030
    sw $t1, 0($s3)
    addiu $t1, $t1, {len}
    sw $t1, 4($s3)
2:  lw $t1, 0x10($s2)              # wait for the next frame: the line counter leaves 0, then comes back
    andi $t1, $t1, 0x3fe
    beqz $t1, 2b
    nop
3:  lw $t1, 0x10($s2)
    andi $t1, $t1, 0x3fe
    bnez $t1, 3b
    nop
    b loop
    nop
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build-emu-saves'); ap.add_argument('--warm', type=float, default=25); ap.add_argument('--span', type=float, default=15)
    ap.add_argument('--tag', default='base')
    a = ap.parse_args()
    w = lst(); data = b''.join(struct.pack('>I', x & 0xffffffff) for x in w)
    code = carts.mips(CART.format(rom=LIST_ROM, n=len(data) - 1, len=len(data)), True)
    assert len(code) <= LIST_ROM - 0x40, len(code)
    rom = bytearray(0x100000)
    rom[:16] = carts.H('80371240 0000000f 80000400 00001444')
    rom[0x20:0x34] = b'RDP BENCH'.ljust(20); rom[0x3b:0x3f] = b'NZZE'
    rom[0x40:0x40 + len(code)] = code; rom[LIST_ROM:LIST_ROM + len(data)] = data
    game = '/Data/N64/Bench.z64'; image = '/Apps/Data/Arcade/n64-mupen/game.bin'
    files = {game: bytes(rom), '/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
             image: open(f'{run.D}/n64-mupen-nanoos/{a.build}/game.bin', 'rb').read(),
             '/Data/launch.txt': f'{image}\n{game}\n'.encode(), '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)}
    out = f'{run.ROOT}/build/insncount'; os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(f'n64-{a.tag}.'): os.unlink(f'{out}/{f}')
    os.environ['SAVETEST_QEMU_ARGS'] = f'-plugin {HERE}/insncount.dylib,out={out}/n64-{a.tag}'
    e = run.Emu('n64bench-' + a.tag, files)
    try:
        time.sleep(a.warm); e.shot('mid'); open(f'{out}/n64-{a.tag}.dump', 'w').close(); time.sleep(1.5)
        time.sleep(a.span); open(f'{out}/n64-{a.tag}.dump', 'w').close(); time.sleep(1); e.shot('end')
    finally:
        e.quit()
    print(f'{len(w)} words per frame; window {out}/n64-{a.tag}.1.txt')


if __name__ == '__main__':
    main()
