#!/usr/bin/env python3
"""Dynarec against interpreter, on a made-up PS1 program, in NanoEmu (no game data).

  tools/ps1diff/ps1diff.py [--build DIR] [--smc] [--wait S]     (needs tools/savetest/build.sh once)

The program (written here, in MIPS) runs two kinds of test and saves the results to the memory card:
  1. self-modifying code: change an instruction of a routine that already ran, with and without the
     BIOS FlushCache, and from the stack
  2. the GTE: every command (several inputs, some saturating) on fixed registers, then all 64
     registers (data + control, FLAG included) are written out
It runs twice on the same core build: normally (dynarec) and with "<disc>.interp" beside the disc
(interpreter), and the two result blocks are compared. --smc adds "<disc>.smc" (strict SMC checks).
--build picks a core build dir under .deps/ps1-gpu-nanoos (default build-emu-saves).
"""
import argparse, os, random, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE) + '/savetest')
import carts, run

NAME = b'DIFF-00000TEST'
RES = 0x80040000          # results buffer, written to the card 128 bytes at a time
NSEC = 128                # 128 * 128 = 16 KiB = two card blocks
GTE_BASE = 0x4a100000
CDLBA = 40
CD_TEST = False           # --cd: also load code from the disc by CD DMA (hangs in NanoEmu so far, see docs/STATUS.md)
TAB = 0x80016100          # input tables, in the exe after the file name (0x80016000)

# GTE commands: name, word. (sf<<19 | mx<<17 | v<<15 | cv<<13 | lm<<10 | op)
def cmd(op, sf=1, mx=0, v=0, cv=0, lm=0):
    return GTE_BASE | sf << 19 | mx << 17 | v << 15 | cv << 13 | lm << 10 | op

CMDS = [('RTPS', cmd(0x01)), ('RTPS-lm', cmd(0x01, lm=1)), ('RTPS-sf0', cmd(0x01, sf=0)), ('NCLIP', cmd(0x06, sf=0)),
        ('OP', cmd(0x0c)), ('OP-sf0', cmd(0x0c, sf=0)), ('DPCS', cmd(0x10)), ('INTPL', cmd(0x11)),
        ('MVMVA-rt-v0', cmd(0x12)), ('MVMVA-rt-v1-tr', cmd(0x12, v=1)), ('MVMVA-ll-v2-bk-lm', cmd(0x12, mx=1, v=2, cv=1, lm=1)),
        ('MVMVA-lc-ir-fc', cmd(0x12, mx=2, v=3, cv=2)), ('MVMVA-sf0', cmd(0x12, sf=0, mx=1, v=1, cv=1)),
        ('NCDS', cmd(0x13)), ('CDP', cmd(0x14)), ('NCDT', cmd(0x16)), ('NCCS', cmd(0x1b)), ('CC', cmd(0x1c)),
        ('NCS', cmd(0x1e)), ('NCT', cmd(0x20)), ('SQR', cmd(0x28)), ('SQR-sf0', cmd(0x28, sf=0)), ('DCPL', cmd(0x29)),
        ('DPCT', cmd(0x2a)), ('AVSZ3', cmd(0x2d, sf=0)), ('AVSZ4', cmd(0x2e, sf=0)), ('RTPT', cmd(0x30)), ('RTPT-lm', cmd(0x30, lm=1)),
        ('GPF', cmd(0x3d)), ('GPL', cmd(0x3e)), ('NCCT', cmd(0x3f))]

DATA_IN = list(range(0, 7)) + [8, 9, 10, 11, 12, 13, 14] + list(range(16, 23)) + [24, 25, 26, 27, 30]   # data regs written
CTRL_IN = list(range(0, 31))                                                                          # control regs written (not FLAG)


def gen_inputs(kind, rnd):
    """One input set: values for DATA_IN, then CTRL_IN. kind: 0 plain, 1 large (saturates), 2 small."""
    def r16(): return rnd.randint(-0x1000, 0x1000) & 0xffff
    def rbig(): return rnd.randint(-0x8000, 0x7fff) & 0xffff
    d = {}
    for n in DATA_IN:
        if n in (0, 2, 4, 12, 13, 14):  d[n] = (r16() if kind != 1 else rbig()) | (r16() if kind != 1 else rbig()) << 16
        elif n in (1, 3, 5, 16, 17, 18, 19):  d[n] = r16() if kind != 1 else rbig()
        elif n == 6 or n in (20, 21, 22):  d[n] = rnd.getrandbits(32)
        elif n in (8, 24):  d[n] = rnd.randint(0, 0x1000) if kind != 1 else rnd.getrandbits(31)
        elif n in (9, 10, 11): d[n] = (rnd.randint(-0x1000, 0x1000) if kind != 1 else rnd.randint(-0x8000, 0x7fff)) & 0xffffffff
        elif n in (25, 26, 27): d[n] = rnd.getrandbits(32) if kind == 1 else rnd.randint(-0x100000, 0x100000) & 0xffffffff
        else: d[n] = rnd.getrandbits(32)
    c = {}
    for n in CTRL_IN:
        if n in (0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 16, 17, 18, 19, 20):      # matrices: 3x16-bit packed
            c[n] = (rnd.randint(-0x1000, 0x1000) & 0xffff) | (rnd.randint(-0x1000, 0x1000) & 0xffff) << 16
        elif n in (5, 6, 7, 13, 14, 15, 21, 22, 23): c[n] = rnd.randint(-0x100000, 0x100000) & 0xffffffff if kind != 1 else rnd.getrandbits(32)
        elif n in (24, 25): c[n] = rnd.randint(-0x10000, 0x10000) & 0xffffffff     # OFX, OFY
        elif n == 26: c[n] = rnd.randint(0, 0xffff) if kind != 2 else 0x100        # H
        elif n in (27, 28): c[n] = rnd.getrandbits(16) if n == 27 else rnd.getrandbits(32)
        elif n in (29, 30): c[n] = rnd.randint(0, 0x1000)
        else: c[n] = rnd.getrandbits(32)
    return [d[n] for n in DATA_IN] + [c[n] for n in CTRL_IN]


def mtc2(rt, rd): return 0x48800000 | rt << 16 | rd << 11
def ctc2(rt, rd): return 0x48c00000 | rt << 16 | rd << 11
def mfc2(rt, rd): return 0x48000000 | rt << 16 | rd << 11
def cfc2(rt, rd): return 0x48400000 | rt << 16 | rd << 11


def build_asm(sets, cd=False):
    """Assemble with real labels: f/f2/call_f/call_f2/setregs/dump are fixed routines in the program."""
    L = []
    L += ['    lui $s0, 0x8004', '    lui $s1, 0x8001', '    ori $s1, $s1, 0x6000', '    move $s2, $s0', '    move $s3, $s0']
    def sw(i, reg='$v0'): return f'    sw {reg}, {i * 4}($s3)'
    L += ['    bal f', '    nop', sw(0)]                                           # 0: 1
    L += ['    lui $t0, 0x2402', '    ori $t0, $t0, 2', '    lui $v1, 0x8001', '    ori $v1, $v1, 0x4000', '    sw $t0, 0($v1)', '    bal f', '    nop', sw(1), '    bal f', '    nop', sw(2)]
    L += ['    lui $t0, 0x2402', '    ori $t0, $t0, 3', '    lui $v1, 0x8001', '    ori $v1, $v1, 0x4000', '    sw $t0, 0($v1)', '    li $t2, 0xa0', '    jalr $t2', '    li $t1, 0x44',
          '    bal f', '    nop', sw(3)]                                           # 3: after FlushCache
    L += ['    bal f2', '    nop', sw(4), '    lui $t0, 0x2442', '    ori $t0, $t0, 0x10', '    lui $v1, 0x8001', '    ori $v1, $v1, 0x4010', '    sw $t0, 4($v1)', '    bal f2', '    nop', sw(5)]
    L += ['    addiu $t3, $sp, -256', '    lui $v1, 0x8001', '    ori $v1, $v1, 0x4000', '    lw $t0, 0($v1)', '    nop', '    sw $t0, 0($t3)', '    lw $t0, 4($v1)', '    nop', '    sw $t0, 4($t3)', '    lw $t0, 8($v1)', '    nop', '    sw $t0, 8($t3)',
          '    sw $sp, 40($s3)', '    sw $t3, 44($s3)', '    jalr $t3', '    nop', sw(6), '    lw $v0, 0($t3)', '    nop', sw(12), '    lui $t0, 0x2402', '    ori $t0, $t0, 7', '    sw $t0, 0($t3)', '    jalr $t3', '    nop', sw(7), '    lw $v0, 0($t3)', '    nop', sw(13)]
    L += ['    lui $t3, 0x8005', '    lui $t0, 0x2402', '    ori $t0, $t0, 9', '    sw $t0, 0($t3)', '    lui $t0, 0x03e0', '    ori $t0, $t0, 8', '    sw $t0, 4($t3)', '    sw $zero, 8($t3)',
          '    jalr $t3', '    nop', sw(8), '    lui $t0, 0x2402', '    ori $t0, $t0, 10', '    sw $t0, 0($t3)', '    jalr $t3', '    nop', sw(9)]

    # 4. code written by DMA (GPU DMA, VRAM round trip) over code that already ran: words 14..20
    def st(addr, word):
        return [f'    lui $t3, {(addr + 0x8000) >> 16 & 0xffff:#x}', f'    lui $t0, {word >> 16:#x}', f'    ori $t0, $t0, {word & 0xffff:#x}', f'    sw $t0, {addr & 0xffff if addr & 0xffff < 0x8000 else (addr & 0xffff) - 0x10000}($t3)']
    def code8(ws):
        return ws + [0] * (8 - len(ws))
    LIV = lambda n: 0x24020000 | n                        # li $v0, n
    ADD = lambda n: 0x24420000 | n                        # addiu $v0, $v0, n
    JR, NOP = 0x03e00008, 0
    def put(base, ws):
        out = []
        for i, w in enumerate(code8(ws)):
            out += st(base + 4 * i, w)
        return out
    def run(i):
        return ['    lui $t3, 0x8007', '    jalr $t3', '    nop', sw(i)]
    def runat(base, i):
        return [f'    lui $t3, {base >> 16:#x}', f'    ori $t3, $t3, {base & 0xffff:#x}', '    jalr $t3', '    nop', sw(i)]
    def dma(src, dst):
        return [f'    lui $a0, {src >> 16:#x}', f'    ori $a0, $a0, {src & 0xffff:#x}', f'    lui $a1, {dst >> 16:#x}', f'    ori $a1, $a1, {dst & 0xffff:#x}', '    bal dmacopy', '    nop']
    G, G2, SA, SB, SP = 0x80070000, 0x80070100, 0x80071200, 0x80071000, 0x80071100
    L += put(G, [LIV(21), JR, NOP]) + runat(G, 14)                                    # 14: 21
    L += put(SB, [LIV(22), JR, NOP]) + dma(SB, G) + runat(G, 15) + runat(G, 16)       # 15,16: 22 (code replaced by DMA)
    L += put(G2, [LIV(31), ADD(1), JR, NOP]) + runat(G2, 17)                          # 17: 32
    L += put(SP, [LIV(31), ADD(100), JR, NOP]) + dma(SP, G2) + runat(G2, 18) + runat(G2, 19)   # 18,19: 131 (one instruction changed)
    L += put(SA, [LIV(21), JR, NOP]) + runat(G, 22) + runat(G, 21) + dma(SA, G) + runat(G, 20)     # 21: hot code; 20: back to 21 after DMA

    # 5. code loaded from the disc by CD DMA (channel 3) over code that already ran: words 23..26
    def cwait(tag):
        return [f'    li $t5, 300000', f'cw{tag}: li $t0, 1', '    sb $t0, 0x1800($t8)', '    lbu $t0, 0x1803($t8)', '    nop', '    andi $t0, $t0, 7',
                f'    bnez $t0, cg{tag}', '    addiu $t5, $t5, -1', f'    bnez $t5, cw{tag}', '    nop', '    b cfail', '    nop',
                f'cg{tag}: li $t0, 0x1f', '    sb $t0, 0x1803($t8)']
    def ccmd(c, ps=()):
        o = ['    sb $zero, 0x1800($t8)']
        for q in ps:
            o += [f'    li $t0, {q:#x}', '    sb $t0, 0x1802($t8)']
        return o + [f'    li $t0, {c:#x}', '    sb $t0, 0x1801($t8)']
    frames = CDLBA + 150
    bcd = lambda v: v // 10 << 4 | v % 10
    CD = ['cdread:', '    lui $t8, 0x1f80', '    move $t9, $ra', '    li $s7, 0']
    CD += ccmd(2, [bcd(frames // 4500), bcd(frames // 75 % 60), bcd(frames % 75)]) + cwait('a')
    CD += ccmd(6) + cwait('b') + cwait('c')
    CD += ['    sb $zero, 0x1800($t8)', '    li $t0, 0x80', '    sb $t0, 0x1803($t8)',
           '    lw $t0, 0x10f0($t8)', '    nop', '    lui $t1, 0', '    ori $t1, $t1, 0x8000', '    or $t0, $t0, $t1', '    sw $t0, 0x10f0($t8)',
           '    lui $t1, 0x1fff', '    ori $t1, $t1, 0xffff', '    and $t2, $a1, $t1', '    sw $t2, 0x10b0($t8)',
           '    lui $t0, 0x20', '    ori $t0, $t0, 0x10', '    sw $t0, 0x10b4($t8)',
           '    lui $t0, 0x1100', '    sw $t0, 0x10b8($t8)', '    lui $t3, 0x0100',
           '    li $t5, 200000', 'cd1: lw $t0, 0x10b8($t8)', '    nop', '    and $t0, $t0, $t3', '    beqz $t0, cd2', '    addiu $t5, $t5, -1', '    bnez $t5, cd1', '    nop', '    li $s7, 2', 'cd2:']
    CD += ccmd(9) + cwait('d')
    CD += ['    li $t5, 300000', 'cdr: li $t0, 1', '    sb $t0, 0x1800($t8)', '    li $t0, 0x1f', '    sb $t0, 0x1803($t8)', '    addiu $t5, $t5, -1', '    bnez $t5, cdr', '    nop',
           '    li $v0, 1', '    or $v0, $v0, $s7', '    jr $t9', '    nop', 'cfail: li $v0, 0', '    jr $t9', '    nop']
    G3 = 0x80072000
    if cd:
      L += put(G3, [LIV(41), JR, NOP]) + runat(G3, 23)                                  # 23: 41
      L += ['    lui $a1, 0x8007', '    ori $a1, $a1, 0x2000', '    bal cdread', '    nop', sw(26)] + runat(G3, 24) + runat(G3, 25)  # 24, 25: 42 (code replaced by the disc read); 26: 1 if the read worked
    L += ['    addiu $s0, $s0, 256']
    nreg = len(DATA_IN) + len(CTRL_IN)
    for k, (name, word) in enumerate(CMDS):
        for s in range(sets):
            L += [f'    lui $a0, {(TAB + (k * sets + s) * 4 * nreg) >> 16:#x}', f'    ori $a0, $a0, {(TAB + (k * sets + s) * 4 * nreg) & 0xffff:#x}',
                  '    bal setregs', '    nop', f'    .word {word:#x}', '    nop', '    nop', '    bal dump', '    nop']
    L += ['    li $a0, 1', '    bal bios', '    li $t1, 0x4a',
          '    move $a0, $s1', '    lui $a1, 2', '    ori $a1, $a1, 0x200', '    bal bios', '    li $t1, 0x32',
          '    move $a0, $v0', '    bal bios', '    li $t1, 0x36',
          '    move $a0, $s1', '    li $a1, 2', '    bal bios', '    li $t1, 0x32',
          '    move $s3, $v0', f'    li $s4, {NSEC}',
          'wl: move $a0, $s3', '    move $a1, $s2', '    li $a2, 128', '    bal bios', '    li $t1, 0x35',
          '    addiu $s2, $s2, 128', '    addiu $s4, $s4, -1', '    bnez $s4, wl', '    nop',
          '    move $a0, $s3', '    bal bios', '    li $t1, 0x36',
          '9:  b 9b', '    nop',
          'bios: li $t2, 0xb0', '    jr $t2', '    nop',
          '    .org 0x4000', 'f: li $v0, 1', '    jr $ra', '    nop', '    .org 0x4010', 'f2: li $v0, 1', '    nop', '    jr $ra', '    nop', '    .org 0x4100']
    # setregs: a0 = table; data regs, then control regs
    L += ['setregs:']
    for i, n in enumerate(DATA_IN):
        L += [f'    lw $t0, {i * 4}($a0)', '    nop', f'    .word {mtc2(8, n):#x}', '    nop']
    for i, n in enumerate(CTRL_IN):
        L += [f'    lw $t0, {(len(DATA_IN) + i) * 4}($a0)', '    nop', f'    .word {ctc2(8, n):#x}', '    nop']
    L += [f'    .word {ctc2(0, 31):#x}', '    nop', '    jr $ra', '    nop']
    # dump: 32 data regs, 32 control regs -> s0, s0 += 256
    L += ['dump:']
    for n in range(32):
        L += [f'    .word {mfc2(8, n):#x}', '    nop', f'    sw $t0, {n * 4}($s0)']
    for n in range(32):
        L += [f'    .word {cfc2(8, n):#x}', '    nop', f'    sw $t0, {128 + n * 4}($s0)']
    L += ['    addiu $s0, $s0, 256', '    jr $ra', '    nop']
    # dmacopy: a0 = source, a1 = destination (kseg0); 8 words, RAM -> VRAM -> RAM through GPU DMA (channel 2)
    L += ['dmacopy:', '    lui $t8, 0x1f80', '    lw $t0, 0x10f0($t8)', '    nop', '    ori $t0, $t0, 0x0800', '    sw $t0, 0x10f0($t8)',
          '    lui $t1, 0x1fff', '    ori $t1, $t1, 0xffff', '    lui $t3, 0x0100',
          '    lui $t0, 0x0400', '    ori $t0, $t0, 2', '    sw $t0, 0x1814($t8)',
          '    lui $t0, 0xa000', '    sw $t0, 0x1810($t8)', '    sw $zero, 0x1810($t8)', '    lui $t0, 1', '    ori $t0, $t0, 0x10', '    sw $t0, 0x1810($t8)',
          '    and $t2, $a0, $t1', '    sw $t2, 0x10a0($t8)', '    lui $t0, 1', '    ori $t0, $t0, 8', '    sw $t0, 0x10a4($t8)',
          '    lui $t0, 0x0100', '    ori $t0, $t0, 0x201', '    sw $t0, 0x10a8($t8)',
          'dw1: lw $t0, 0x10a8($t8)', '    nop', '    and $t0, $t0, $t3', '    bnez $t0, dw1', '    nop',
          '    lui $t0, 0x0400', '    ori $t0, $t0, 3', '    sw $t0, 0x1814($t8)',
          '    lui $t0, 0xc000', '    sw $t0, 0x1810($t8)', '    sw $zero, 0x1810($t8)', '    lui $t0, 1', '    ori $t0, $t0, 0x10', '    sw $t0, 0x1810($t8)',
          '    and $t2, $a1, $t1', '    sw $t2, 0x10a0($t8)', '    lui $t0, 1', '    ori $t0, $t0, 8', '    sw $t0, 0x10a4($t8)',
          '    lui $t0, 0x0100', '    ori $t0, $t0, 0x200', '    sw $t0, 0x10a8($t8)',
          'dw2: lw $t0, 0x10a8($t8)', '    nop', '    and $t0, $t0, $t3', '    bnez $t0, dw2', '    nop',
          '    jr $ra', '    nop']
    if cd:
        L += CD
    return '\n'.join(L) + '\n'


def disc(name, code, extra=None):
    """A one-file disc: code is loaded at 0x80010000 (name at +0x6000, tables from +0x6100)."""
    exe = bytearray(2048)
    exe[:8] = b'PS-X EXE'
    struct.pack_into('<4I', exe, 0x10, 0x80010000, 0, 0x80010000, len(code))
    struct.pack_into('<I', exe, 0x30, 0x801fff00)
    exe = bytes(exe + code)
    cnf = b'BOOT = cdrom:\\MAIN.EXE;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n'
    both = lambda f, v: struct.pack('<' + f, v) + struct.pack('>' + f, v)

    def rec(n, lba, size, d=0):
        b = bytes([0]) + both('I', lba) + both('I', size) + bytes(7) + bytes([2 * d, 0, 0]) + both('H', 1) + bytes([len(n)]) + n
        b += bytes(1 - len(n) % 2)
        return bytes([len(b) + 1]) + b
    nsec = (len(exe) + 2047) // 2048
    total = max(24 + nsec + 8, max(extra or {0: 0}) + 1)
    sec = {22: rec(b'\0', 22, 2048, 1) + rec(b'\1', 22, 2048, 1) + rec(b'MAIN.EXE;1', 24, len(exe)) + rec(b'SYSTEM.CNF;1', 23, len(cnf)),
           23: cnf, 17: b'\xffCD001\1', 18: b'\1\0' + struct.pack('<IH', 22, 1) + b'\0\0', 20: b'\1\0' + struct.pack('>IH', 22, 1) + b'\0\0'}
    sec.update(extra or {})
    pvd = bytearray(2048)
    pvd[:8] = b'\1CD001\1\0'; pvd[8:40] = b'PLAYSTATION'.ljust(32); pvd[40:72] = b'DIFFTEST'.ljust(32)
    pvd[80:88] = both('I', total); pvd[120:132] = both('H', 1) + both('H', 1) + both('H', 2048)
    pvd[132:140] = both('I', 10); pvd[140:144] = struct.pack('<I', 18); pvd[148:152] = struct.pack('>I', 20)
    pvd[156:190] = sec[22][:34]
    sec[16] = bytes(pvd)
    for i in range(0, len(exe), 2048):
        sec[24 + i // 2048] = exe[i:i + 2048].ljust(2048, b'\0')
    out = bytearray()
    bcd = lambda v: v // 10 << 4 | v % 10
    for lba in range(total):
        a = lba + 150
        out += b'\0' + b'\xff' * 10 + b'\0' + bytes([bcd(a // 4500), bcd(a // 75 % 60), bcd(a % 75), 2]) + \
            bytes.fromhex('0000080000000800') + sec.get(lba, b'').ljust(2048, b'\0') + bytes(280)
    base = os.path.basename(name)
    return {name + '.bin': bytes(out),
            name + '.cue': f'FILE "{base}.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n'.encode()}


def make_exe(sets, seed=1, cd=False):
    code = bytearray(carts.mips(build_asm(sets, cd), False))
    assert len(code) < 0x6000, hex(len(code))
    code = code.ljust(0x6000, b'\0')
    code += b'bu00:' + NAME + b'\0'
    code = code.ljust(0x6100, b'\0')
    rnd = random.Random(seed)
    for k in range(len(CMDS)):
        for s in range(sets):
            for v in gen_inputs(s % 3, rnd):
                code += struct.pack('<I', v & 0xffffffff)
    return bytes(code)


def run_one(label, extra_files, build, wait, sets):
    game = '/Data/PS1/Diff test (Disc 1)'
    cdcode = struct.pack('<8I', 0x2402002a, 0x03e00008, 0, 0, 0, 0, 0, 0).ljust(2048, b'\0')   # li $v0, 42; jr $ra
    files = dict(disc(game, make_exe(sets, cd=CD_TEST), {CDLBA: cdcode}))
    files.update(extra_files)
    image = '/Apps/Data/Arcade/ps1-gpu/game.bin'
    files.update({
        '/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
        image: open(f'{run.D}/ps1-gpu-nanoos/{build}/game.bin', 'rb').read(),
        '/Data/launch.txt': f'{image}\n{game}.cue\n'.encode(),
        '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)})
    e = run.Emu('ps1diff-' + label, files)
    import time
    try:
        end = time.time() + wait
        save = '/Data/PS1/Diff test.mcr'
        while time.time() < end:
            got = e.store(save)
            if got and len(got) == 0x20000 and got[0x2000:0x6000] != bytes(0x4000):
                time.sleep(1.5)
                got = e.store(save) or got
                return got[0x2000:0x6000], e.opened()
            time.sleep(0.5)
        e.shot('fail')
        return None, e.opened()
    finally:
        e.quit()


def words(b): return struct.unpack('<%dI' % (len(b) // 4), b)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build-emu-saves'); ap.add_argument('--wait', type=float, default=120)
    ap.add_argument('--smc', action='store_true'); ap.add_argument('--sets', type=int, default=3)
    ap.add_argument('--cd', action='store_true')
    a = ap.parse_args()
    global CD_TEST
    CD_TEST = a.cd
    cue = '/Data/PS1/Diff test (Disc 1)'
    extra = {cue + '.smc': b'x'} if a.smc else {}
    drc, log1 = run_one('drc', dict(extra), a.build, a.wait, a.sets)
    itp, log2 = run_one('interp', {cue + '.interp': b'x', **extra}, a.build, a.wait, a.sets)
    if drc is None or itp is None:
        print('FAIL: no result', 'drc' if drc is None else '', 'interp' if itp is None else '')
        print((log1 if drc is None else log2)[-800:]); return 1
    os.makedirs(run.OUT, exist_ok=True)
    open(f'{run.OUT}/ps1diff-{a.build}-drc.bin', 'wb').write(drc); open(f'{run.OUT}/ps1diff-{a.build}-interp.bin', 'wb').write(itp)
    d, i = words(drc), words(itp)
    names = ['smc:patched-f-no-flush(1st run)', 'smc:patched f, no flush', 'smc:again', 'smc:patched f + FlushCache', 'smc:f2 plain', 'smc:patched f2 insn 2',
             'smc:copy on stack', 'smc:patched stack code', 'smc:fresh code', 'smc:fresh code overwritten',
             '', '', '', '', 'dma:first run (21)', 'dma:replaced by DMA (22)', 'dma:again (22)', 'dma:before (32)', 'dma:1 insn changed (131)', 'dma:again (131)', 'dma:hot code replaced by DMA (21)', 'dma:hot, before (22)', 'dma:hot, before again (22)', 'cd:before (41)', 'cd:after disc read (42)', 'cd:again (42)', 'cd:read worked (1)']
    print('extra words:', [hex(x) for x in d[10:14]], [hex(x) for x in i[10:14]])
    print(f'{"test":34} {"dynarec":>10} {"interp":>10}')
    for n in list(range(10)) + list(range(14, 27 if CD_TEST else 23)):
        print(f'{names[n]:34} {d[n]:10x} {i[n]:10x}' + ('' if d[n] == i[n] else '   <-- DIFFERENT'))
    bad = 0
    nreg = 64
    for k, (name, _) in enumerate(CMDS):
        for s in range(a.sets):
            off = 64 * (1 + k * a.sets + s)
            x, y = d[off:off + nreg], i[off:off + nreg]
            if x != y:
                bad += 1
                regs = [(('d%d' % n if n < 32 else 'c%d' % (n - 32)), x[n], y[n]) for n in range(nreg) if x[n] != y[n]]
                print(f'GTE {name} input set {s}: ' + ', '.join(f'{r}={p:#x}/{q:#x}' for r, p, q in regs[:12]) + (' ...' if len(regs) > 12 else ''))
    print(f'GTE: {len(CMDS) * a.sets - bad} of {len(CMDS) * a.sets} command runs identical (dynarec/interp shown as a/b)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
