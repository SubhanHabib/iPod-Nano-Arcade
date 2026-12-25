#!/usr/bin/env python3
"""Instruction counts for the N64 CPU dynarec in NanoEmu on a made-up integer / 64-bit / FPU / call loop (no game data).

The cart DMAs its second part from ROM to cached RAM (0x80100000) and loops forever there: integer ALU,
byte/half/word loads and stores, 64-bit ld/sd/daddu/dsll, a jal/jr call (jal fills the dynarec's return-address table; bal does not), cvt/mul/add.s with a compare and branch,
and a data dependent branch. The loop-head translation block runs once per iteration, so the report gives host ARM
instructions per guest iteration (and per guest instruction: about 40 on the common path). Nothing here touches
the RDP, RSP or audio.

  python3 tools/insncount/n64cpubench.py [--build build-emu-saves] [--warm 20] [--span 10] [--tag cpu]"""
import argparse, os, struct, subprocess, sys, tempfile, time, collections
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE + '/../savetest']
import carts, run

BOOT = '''
    lui $t0, 0xa460
    lui $t1, 0x0010
    sw $t1, 0($t0)                 # RAM 0x00100000
    lui $t1, 0x1000
    ori $t1, $t1, 0x2000
    sw $t1, 4($t0)                 # ROM 0x2000
    li $t1, {n}
    sw $t1, 12($t0)
1:  lw $t1, 16($t0)
    andi $t1, $t1, 3
    bnez $t1, 1b
    nop
    lui $t0, 0x8010
    jr $t0
    nop
'''

MAIN = '''
    lui $s0, 0x8020
    move $s1, $zero
    move $s2, $zero
    li $s3, 0x7ffc
    lui $t0, 0x3f80
    mtc1 $t0, $f2
    lui $t0, 0x3f00
    mtc1 $t0, $f4
    mtc1 $zero, $f6
main:
    and $t0, $s1, $s3
    addu $t1, $s0, $t0
    lw $t2, 0($t1)
    addu $s2, $s2, $t2
    sll $t3, $s2, 3
    xor $s2, $s2, $t3
    sw $s2, 4($t1)
    lbu $t4, 1($t1)
    sb $t4, 8($t1)
    lh $t5, 2($t1)
    addu $s2, $s2, $t5
    daddu $t6, $s2, $s1
    dsll $t6, $t6, 7
    sd $t6, 16($t1)
    ld $t7, 16($t1)
    dsrl $t7, $t7, 3
    xor $s2, $s2, $t7
    jal 0x00100200
    move $a0, $s2
    mtc1 $s1, $f8
    cvt.s.w $f8, $f8
    mul.s $f10, $f8, $f4
    add.s $f6, $f6, $f10
    swc1 $f6, 24($t1)
    c.lt.s $f6, $f2
    bc1t skip
    nop
    sub.s $f6, $f6, $f2
skip:
    andi $t8, $s2, 1
    beqz $t8, even
    nop
    addiu $s2, $s2, 3
even:
    addiu $s1, $s1, 4
    b main
    nop
    .org 0x200
fn: addu $v0, $a0, $s1
    sll $v0, $v0, 1
    jr $ra
    xor $s2, $s2, $v0
'''


def asm(src):
    llvm = os.environ.get('LLVM', '/opt/homebrew/opt/llvm/bin') + '/'
    with tempfile.TemporaryDirectory() as d:
        open(d + '/a.s', 'w').write('.set noreorder\n.set noat\n.text\n' + src)
        subprocess.check_call([llvm + 'llvm-mc', '-triple=mips-unknown-elf', '-mcpu=mips3', '-filetype=obj', d + '/a.s', '-o', d + '/a.o'])
        subprocess.check_call([llvm + 'llvm-objcopy', '-O', 'binary', '-j', '.text', d + '/a.o', d + '/a.bin'])
        return open(d + '/a.bin', 'rb').read()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build-emu-saves'); ap.add_argument('--warm', type=float, default=20); ap.add_argument('--span', type=float, default=10)
    ap.add_argument('--tag', default='cpu')
    a = ap.parse_args()
    main_code = asm(MAIN)
    boot = asm(BOOT.format(n=len(main_code) + 8 - 1 | 7))
    assert len(boot) <= 0x1000 - 0x40
    rom = bytearray(0x100000)
    rom[:16] = carts.H('80371240 0000000f 80000400 00001444')
    rom[0x20:0x34] = b'CPU BENCH'.ljust(20); rom[0x3b:0x3f] = b'NZZE'
    rom[0x40:0x40 + len(boot)] = boot; rom[0x2000:0x2000 + len(main_code)] = main_code
    game = '/Data/N64/Bench.z64'; image = '/Apps/Data/Arcade/n64-mupen/game.bin'
    files = {game: bytes(rom), '/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
             image: open(f'{run.D}/n64-mupen-nanoos/{a.build}/game.bin', 'rb').read(),
             '/Data/launch.txt': f'{image}\n{game}\n'.encode(), '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)}
    out = f'{run.ROOT}/build/insncount'; os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(f'n64-{a.tag}.'): os.unlink(f'{out}/{f}')
    os.environ['SAVETEST_QEMU_ARGS'] = f'-plugin {HERE}/insncount.dylib,out={out}/n64-{a.tag}'
    e = run.Emu('n64cpu-' + a.tag, files)
    try:
        time.sleep(a.warm); open(f'{out}/n64-{a.tag}.dump', 'w').close(); time.sleep(1.5)
        time.sleep(a.span); open(f'{out}/n64-{a.tag}.dump', 'w').close(); time.sleep(1)
    finally:
        e.quit()
    print(f'window {out}/n64-{a.tag}.1.txt')


if __name__ == '__main__':
    main()
