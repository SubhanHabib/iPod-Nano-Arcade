#!/usr/bin/env python3
"""Instruction counts for the PS1 core in NanoEmu on a made-up scene (no game data).

A tiny PS1 program draws the same synthetic scene over and over with plain GP0 writes (a clear, flat,
gouraud and textured triangles and quads in 4, 8 and 15 bit, semi-transparent ones, sprites, large triangles)
while 8 SPU voices play with reverb on. QEMU runs the real ARM code with tools/insncount/insncount.dylib;
the executed instructions of two windows (after a warm-up) go through report.py to a per-function table.
The renderer is forced to unai (renderer.txt = cpu): NanoEmu has no MBX, so what the MBX renderer spends on the
CPU side (command and scene building) is not counted here.

  python3 tools/insncount/ps1bench.py [--build build-emu-saves] [--warm 25] [--span 20] [--tag base]
Needs tools/savetest/build.sh once and `make -C tools/insncount`. Output: build/insncount/ps1-<tag>-*.txt, then the table."""
import argparse, os, random, signal, struct, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE + '/../savetest', HERE + '/../ps1diff']
import carts, run, ps1diff

GP0 = 0x1f801810


def rgb(r, g, b): return b << 16 | g << 8 | r


def xy(x, y): return (y & 0xffff) << 16 | (x & 0xffff)


def scene(seed=7):
    r = random.Random(seed)
    w = []
    # VRAM setup: textures. 15 bit at (320,0) 64x64; 8 bit at (384,0) 32 halfwords x 64; 4 bit at (448,0) 16 x 64; cluts at y 500/501
    def upload(x, y, wd, ht, gen):
        w.extend([0xa0000000, xy(x, y), xy(wd, ht)] + [gen() for _ in range(wd * ht // 2)])
    upload(320, 0, 64, 64, lambda: r.getrandbits(32) | 0x80008000)
    upload(384, 0, 32, 64, lambda: r.getrandbits(32))
    upload(448, 0, 16, 64, lambda: r.getrandbits(32))
    upload(0, 500, 256, 1, lambda: r.getrandbits(32) & 0x7fff7fff)
    upload(0, 501, 16, 1, lambda: r.getrandbits(32) & 0x7fff7fff)
    return w


def frame_scene(seed=7):
    r = random.Random(seed + 1)
    w = [0xe1000000 | 0x400, 0xe3000000, 0xe4000000 | 239 << 10 | 319, 0xe5000000, 0xe2000000]
    w += [0x02000000 | rgb(10, 20, 40), xy(0, 0), xy(320, 240)]                      # clear
    page15 = 5 | 2 << 7; page8 = 6 | 1 << 7; page4 = 7
    clut8 = (500 << 6) << 16; clut4 = (501 << 6) << 16
    def v(): return xy(r.randrange(0, 300), r.randrange(0, 220))
    def near(p, d):
        x, y = p & 0xffff, p >> 16
        return xy(min(319, max(0, x + r.randrange(-d, d))), min(239, max(0, y + r.randrange(-d, d))))
    def tri(cmd, d, textured, page=0, clut=0, gouraud=False):
        a = v(); pts = [a, near(a, d), near(a, d)]
        for i, p in enumerate(pts):
            if gouraud or i == 0: w.append(((cmd & 0xff) << 24 if i == 0 else 0) | rgb(r.randrange(40, 255), r.randrange(40, 255), r.randrange(40, 255)))
            w.append(p)
            if textured:
                w.append((clut if i == 0 else page if i == 1 else 0) << (0 if False else 0) | (r.randrange(0, 63) | r.randrange(0, 63) << 8))
    def tpage(cmd, d, page, clut, gouraud):
        a = v(); pts = [a, near(a, d), near(a, d)]
        for i, p in enumerate(pts):
            if gouraud or i == 0: w.append((cmd << 24 if i == 0 else 0) | rgb(r.randrange(60, 255), r.randrange(60, 255), r.randrange(60, 255)))
            w.append(p)
            extra = clut if i == 0 else (page << 16 if i == 1 else 0)
            w.append(extra | r.randrange(0, 63) | r.randrange(0, 63) << 8)
    def quad(cmd, d):   # flat or gouraud untextured quad
        a = v(); pts = [a, near(a, d), near(a, d), near(a, d)]
        for i, p in enumerate(pts):
            if (cmd & 0x10) or i == 0: w.append((cmd << 24 if i == 0 else 0) | rgb(r.randrange(60, 255), r.randrange(60, 255), r.randrange(60, 255)))
            w.append(p)
    def tquad(cmd, d, page, clut):
        a = v(); pts = [a, near(a, d), near(a, d), near(a, d)]
        for i, p in enumerate(pts):
            if (cmd & 0x10) or i == 0: w.append((cmd << 24 if i == 0 else 0) | rgb(r.randrange(60, 255), r.randrange(60, 255), r.randrange(60, 255)))
            w.append(p)
            w.append((clut if i == 0 else page << 16 if i == 1 else 0) | r.randrange(0, 63) | r.randrange(0, 63) << 8)
    def sprite(cmd, wd, ht, clut):
        w.append(cmd << 24 | rgb(128, 128, 128)); w.append(v()); w.append(clut | r.randrange(0, 40) | r.randrange(0, 40) << 8)
        if (cmd & 0x18) == 0: w.append(xy(wd, ht))
    for _ in range(40): tri(0x20, 28, False)                                         # flat
    for _ in range(40): tri(0x30, 28, False, gouraud=True)                           # gouraud
    for _ in range(12): quad(0x28, 24)
    for _ in range(12): quad(0x38, 24)
    for _ in range(12): quad(0x2a, 24)                                               # semi-transparent flat quad
    for _ in range(24): tpage(0x24, 26, page15, 0, False)                            # textured 15 bit
    for _ in range(24): tpage(0x34, 26, page8, clut8, True)                          # textured gouraud 8 bit (page word needs its own E1 semantics)
    for _ in range(24): tpage(0x24, 26, page4, clut4, False)                         # textured 4 bit
    for _ in range(12): tquad(0x2c, 30, page8, clut8)
    for _ in range(12): tquad(0x3c, 30, page15, 0)
    for _ in range(8): tquad(0x2e, 30, page8 | 0x20, clut8)                          # semi-transparent textured quad
    w.append(0xe1000000 | 0x400 | 6 | 1 << 7)                                        # sprites use the E1 page
    for _ in range(40): sprite(0x64, 16, 16, clut8)
    for _ in range(20): sprite(0x7c, 0, 0, clut8)
    w.append(0xe1000000 | 0x400 | 7)
    for _ in range(20): sprite(0x64, 24, 24, clut4)
    for _ in range(6): tri(0x20, 120, False)                                         # large flat
    for _ in range(4): tri(0x30, 120, False, gouraud=True)                           # large gouraud
    return w


def build_asm(vram, frame, scenes=0):
    A = ['    lui $s7, 0x1f80', '    ori $s7, $s7, 0x1810', '    lui $s6, 0x1f80', '    ori $s6, $s6, 0x1c00']
    for g in (0x00000000, 0x03000000, 0x05000000, 0x06c60260 | 0, 0x07042018, 0x08000001):
        A += [f'    lui $t0, {g >> 16:#x}', f'    ori $t0, $t0, {g & 0xffff:#x}', '    sw $t0, 4($s7)']
    # SPU: one looping ADPCM block at SPU RAM 0x1000, 8 voices, reverb on
    A += ['    li $t0, 0x200', '    sh $t0, 0x1a6($s6)']
    for hw in (0x0a, 0x0701, 0x3412, 0x7856, 0xbc9a, 0xf0de, 0x1111, 0x2222):
        pass
    for hw in (0x070a, 0x3412, 0x7856, 0xbc9a, 0xf0de, 0x1234, 0x5678, 0x9abc):
        A += [f'    li $t0, {hw:#x}', '    sh $t0, 0x1a8($s6)']
    A += ['    li $t0, 0xc080', '    sh $t0, 0x1aa($s6)', '    li $t0, 0x3fff', '    sh $t0, 0x180($s6)', '    sh $t0, 0x182($s6)',
          '    li $t0, 0x2000', '    sh $t0, 0x184($s6)', '    sh $t0, 0x186($s6)', '    li $t0, 0x1c00', '    sh $t0, 0x1a2($s6)']
    for v in range(8):
        b = v * 16
        A += ['    li $t0, 0x1800', f'    sh $t0, {b}($s6)', f'    sh $t0, {b + 2}($s6)', f'    li $t0, {0x0800 + 0x180 * v:#x}', f'    sh $t0, {b + 4}($s6)',
              '    li $t0, 0x200', f'    sh $t0, {b + 6}($s6)', '    li $t0, 0x00ff', f'    sh $t0, {b + 8}($s6)', '    li $t0, 0x1fc0', f'    sh $t0, {b + 10}($s6)']
    A += ['    li $t0, 0xff', '    sh $t0, 0x198($s6)', '    sh $t0, 0x188($s6)']
    # vram upload
    A += ['    lui $s1, 0x8001', '    ori $s1, $s1, 0x1000', f'    li $t9, {len(vram)}', '    sll $t9, $t9, 2', '    addu $s2, $s1, $t9',
          'up: lw $t0, 0($s1)', '    addiu $s1, $s1, 4', '    nop', '    sw $t0, 0($s7)', '    bne $s1, $s2, up', '    nop']
    A += ['    lui $s3, 0x8001', '    ori $s3, $s3, 0x1000', '    addu $s3, $s3, $t9', f'    li $t9, {len(frame)}', '    sll $t9, $t9, 2', '    addu $s4, $s3, $t9']
    if scenes:   # draw this many scenes, then sit still so the picture can be compared
        A += [f'    li $s5, {scenes}', 'loop: move $s1, $s3', 'fr: lw $t0, 0($s1)', '    addiu $s1, $s1, 4', '    nop', '    sw $t0, 0($s7)', '    bne $s1, $s4, fr', '    nop',
              '    addiu $s5, $s5, -1', '    bne $s5, $zero, loop', '    nop', 'idle: b idle', '    nop']
    else:
        A += ['loop: move $s1, $s3', 'fr: lw $t0, 0($s1)', '    addiu $s1, $s1, 4', '    nop', '    sw $t0, 0($s7)', '    bne $s1, $s4, fr', '    nop', '    b loop', '    nop']
    return '\n'.join(A) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build-emu-saves'); ap.add_argument('--warm', type=float, default=25); ap.add_argument('--span', type=float, default=20)
    ap.add_argument('--tag', default='base'); ap.add_argument('--scenes', type=int, default=0, help='draw N scenes, then idle (for the picture check); 0 = loop forever')
    a = ap.parse_args()
    vram, frame = scene(), frame_scene()
    code = bytearray(carts.mips(build_asm(vram, frame, a.scenes), False))
    assert len(code) < 0x1000, len(code)
    code = code.ljust(0x1000, b'\0') + b''.join(struct.pack('<I', x & 0xffffffff) for x in vram + frame)
    game = '/Data/PS1/Bench (Disc 1)'
    files = dict(ps1diff.disc(game, bytes(code)))
    image = '/Apps/Data/Arcade/ps1-gpu/game.bin'
    files.update({'/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
                  image: open(f'{run.D}/ps1-gpu-nanoos/{a.build}/game.bin', 'rb').read(),
                  '/Data/launch.txt': f'{image}\n{game}.cue\n'.encode(), '/Data/PS1/renderer.txt': b'cpu',
                  '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)})
    out = f'{run.ROOT}/build/insncount'; os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(f'ps1-{a.tag}.'): os.unlink(f'{out}/{f}')
    os.environ['SAVETEST_QEMU_ARGS'] = f'-plugin {HERE}/insncount.dylib,out={out}/ps1-{a.tag}'
    e = run.Emu('ps1bench-' + a.tag, files)
    try:
        if a.scenes:
            time.sleep(a.warm); e.shot('end')
            return
        time.sleep(a.warm); open(f'{out}/ps1-{a.tag}.dump', 'w').close(); time.sleep(1.5)      # 0: everything up to now (dropped)
        time.sleep(a.span); open(f'{out}/ps1-{a.tag}.dump', 'w').close(); time.sleep(1)        # 1: the window
        e.shot('end')
    finally:
        e.quit()
    print(f'scene: {len(vram)} words upload, {len(frame)} words per scene; window {out}/ps1-{a.tag}.1.txt')


if __name__ == '__main__':
    main()
