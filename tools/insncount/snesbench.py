#!/usr/bin/env python3
"""Instruction counts for the SNES core (snes9x) in NanoEmu on a made-up cartridge (no game data).
The program, written here in 65816 (a small assembler is built in), sets up mode 1 (two 4 bit and one 2 bit
background, sprites, colour math), fills VRAM, CGRAM and OAM with random data, and each frame scrolls the
backgrounds, moves 128 sprites, copies OAM by DMA and runs some game logic.
  python3 tools/insncount/snesbench.py [--build build-emu-saves] [--warm 20] [--span 10] [--tag base]
Needs tools/savetest/build.sh once and `make -C tools/insncount`. Output: build/insncount/snes-<tag>.{0,1,2}.txt"""
import argparse, os, random, struct, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE + '/../savetest']
import run

OPS = {  # mnemonic: {mode: opcode}; modes: imp, imm, abs, abx, rel, dp
    'lda': {'imm': 0xa9, 'abs': 0xad, 'abx': 0xbd, 'dp': 0xa5}, 'ldx': {'imm': 0xa2, 'abs': 0xae}, 'ldy': {'imm': 0xa0, 'abs': 0xac},
    'sta': {'abs': 0x8d, 'abx': 0x9d, 'dp': 0x85}, 'stx': {'abs': 0x8e}, 'sty': {'abs': 0x8c},
    'adc': {'imm': 0x69, 'abs': 0x6d, 'abx': 0x7d}, 'sbc': {'imm': 0xe9, 'abs': 0xed, 'abx': 0xfd},
    'and': {'imm': 0x29, 'abs': 0x2d, 'abx': 0x3d}, 'ora': {'imm': 0x09, 'abs': 0x0d, 'abx': 0x1d}, 'eor': {'imm': 0x49, 'abs': 0x4d, 'abx': 0x5d},
    'cmp': {'imm': 0xc9, 'abs': 0xcd}, 'cpx': {'imm': 0xe0}, 'inc': {'abs': 0xee, 'abx': 0xfe}, 'dec': {'abs': 0xce},
    'inx': {'imp': 0xe8}, 'iny': {'imp': 0xc8}, 'dex': {'imp': 0xca}, 'dey': {'imp': 0x88}, 'asl': {'imp': 0x0a}, 'lsr': {'imp': 0x4a}, 'rol': {'imp': 0x2a},
    'tax': {'imp': 0xaa}, 'txs': {'imp': 0x9a}, 'xce': {'imp': 0xfb}, 'clc': {'imp': 0x18}, 'sec': {'imp': 0x38}, 'sei': {'imp': 0x78}, 'nop': {'imp': 0xea},
    'rep': {'b': 0xc2}, 'sep': {'b': 0xe2}, 'jmp': {'abs': 0x4c}, 'jsr': {'abs': 0x20}, 'rts': {'imp': 0x60},
    'bra': {'rel': 0x80}, 'bne': {'rel': 0xd0}, 'beq': {'rel': 0xf0}, 'bpl': {'rel': 0x10}, 'bmi': {'rel': 0x30}, 'bcc': {'rel': 0x90}, 'bcs': {'rel': 0xb0},
}


def assemble(src, org=0x8000):
    lines = []
    for l in src.split('\n'):
        l = l.split(';')[0].strip()
        if l: lines.append(l)
    m = x = 8                                           # register widths after reset (emulation mode)
    items = []; labels = {}; pc = org
    for l in lines:
        if l.endswith(':'): labels[l[:-1]] = pc; continue
        mn, _, arg = l.partition(' '); arg = arg.strip(); mn = mn.lower()
        t = OPS[mn]
        if mn in ('rep', 'sep'):
            v = int(arg[1:].lstrip('$'), 16); items.append((pc, 'b', t['b'], v)); pc += 2
            if v & 0x20: m = 16 if mn == 'rep' else 8
            if v & 0x10: x = 16 if mn == 'rep' else 8
            continue
        if not arg: items.append((pc, 'imp', t['imp'], 0)); pc += 1; continue
        if arg.startswith('#'):
            n = 2 if (m == 16 and mn in ('lda', 'adc', 'sbc', 'and', 'ora', 'eor', 'cmp')) or (x == 16 and mn in ('ldx', 'ldy', 'cpx')) else 1
            items.append((pc, 'imm', t['imm'], (arg[1:], n))); pc += 1 + n; continue
        if 'rel' in t: items.append((pc, 'rel', t['rel'], arg)); pc += 2; continue
        if arg.endswith(',x'):
            items.append((pc, 'abx', t['abx'], arg[:-2])); pc += 3; continue
        mode = 'dp' if 'dp' in t and arg.startswith('<') else 'abs'
        if mode == 'dp': items.append((pc, 'dp', t['dp'], arg[1:])); pc += 2
        else: items.append((pc, 'abs', t['abs'], arg)); pc += 3
    def val(s):
        s = s.strip()
        return labels[s] if s in labels else int(s.lstrip('$'), 16) if s.startswith('$') else int(s)
    out = bytearray()
    for pc, mode, op, a in items:
        out.append(op)
        if mode == 'b': out.append(a)
        elif mode == 'imm': out += (val(a[0]) & ((1 << 8 * a[1]) - 1)).to_bytes(a[1], 'little')
        elif mode == 'rel': d = val(a) - (pc + 2); assert -128 <= d < 128, (a, d); out.append(d & 255)
        elif mode == 'dp': out.append(val(a))
        elif mode in ('abs', 'abx'): out += struct.pack('<H', val(a))
    return bytes(out)


def program():
    s = '''
        sei
        clc
        xce
        rep #$38
        ldx #$1fff
        txs
        sep #$20
        lda #$80
        sta $2100
        lda #$63
        sta $2101
        lda #$01
        sta $2105
        lda #$00
        sta $2107
        lda #$04
        sta $2108
        lda #$08
        sta $2109
        lda #$22
        sta $210b
        lda #$04
        sta $210c
        lda #$80
        sta $2115
        lda #$01
        sta $4300
        lda #$18
        sta $4301
        lda #$00
        sta $4304
        lda #$00
        sta $2116
        sta $2117
        ldx #$8800
        stx $4302
        ldx #$7000
        stx $4305
        lda #$01
        sta $420b
        lda #$00
        sta $2116
        lda #$38
        sta $2117
        ldx #$8800
        stx $4302
        ldx #$7000
        stx $4305
        lda #$01
        sta $420b
        lda #$00
        sta $2116
        lda #$70
        sta $2117
        ldx #$8800
        stx $4302
        ldx #$2000
        stx $4305
        lda #$01
        sta $420b
        lda #$00
        sta $4300
        lda #$22
        sta $4301
        lda #$00
        sta $2121
        ldx #$8800
        stx $4302
        ldx #$0200
        stx $4305
        lda #$01
        sta $420b
        rep #$20
        ldx #$0000
    cp:
        lda $9000,x
        sta $0000,x
        inx
        inx
        cpx #$0220
        bne cp
        sep #$20
        lda #$17
        sta $212c
        lda #$02
        sta $212d
        sta $2130
        lda #$41
        sta $2131
        lda #$0f
        sta $2100
    main:
        lda $4210
        bpl main
        rep #$20
        lda $0600
        inc $0600
        sep #$20
        lda $0600
        sta $210d
        lda $0601
        sta $210d
        lda $0600
        lsr
        sta $210f
        lda #$00
        sta $210f
        lda $0600
        sta $2110
        lda #$00
        sta $2110
        lda $0600
        asl
        sta $2111
        lda #$00
        sta $2111
        lda #$00
        sta $2102
        sta $2103
        lda #$00
        sta $4310
        lda #$04
        sta $4311
        ldx #$0000
        stx $4312
        lda #$00
        sta $4314
        ldx #$0220
        stx $4315
        lda #$02
        sta $420b
        ldx #$0000
    mv:
        inc $0000,x
        inx
        inx
        inx
        inx
        cpx #$0200
        bne mv
        rep #$20
        ldx #$0700
    lg:
        lda $0602
        clc
        adc $0604
        sta $0604
        eor $0606
        sta $0602
        lda $0608
        asl
        adc $0602
        sta $0608
        dex
        bne lg
        sep #$20
        jmp main
    '''
    return assemble(s)


def cart():
    r = bytearray(0x20000)
    rnd = random.Random(3)
    r[0x800:0x7fc0] = bytes(rnd.getrandbits(8) for _ in range(0x7fc0 - 0x800))
    code = program(); assert len(code) < 0x800, len(code)
    r[:len(code)] = code
    r[0x7fc0:0x7fd5] = b'SNES BENCH'.ljust(21)
    r[0x7fd5:0x7fdc] = bytes([0x20, 0, 7, 0, 1, 0, 0])
    r[0x7fe0:0x8000] = struct.pack('<16H', *[0x8000] * 16)
    r[0x7fdc:0x7fe0] = bytes.fromhex('ffff0000')
    s = sum(r) & 0xffff
    r[0x7fdc:0x7fe0] = struct.pack('<2H', s ^ 0xffff, s)
    return bytes(r)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build-emu-saves'); ap.add_argument('--warm', type=float, default=20); ap.add_argument('--span', type=float, default=10)
    ap.add_argument('--tag', default='base'); ap.add_argument('--dump-rom', action='store_true')
    a = ap.parse_args()
    rom = cart()
    if a.dump_rom: open('/tmp/snesbench.sfc', 'wb').write(rom)
    game = '/Data/SNES/Bench.sfc'; image = '/Apps/Data/Arcade/snes/game.bin'
    files = {game: rom, '/Apps/Data/Arcade/game.bin': open(run.HERE + '/fe/build/game.bin', 'rb').read(),
             image: open(f'{run.D}/snes-nanoos/{a.build}/game.bin', 'rb').read(),
             '/Data/launch.txt': f'{image}\n{game}\n'.encode(), '/Data/ArcadeSaves.bin': bytes(run.SLOTS * run.SLOT)}
    out = f'{run.ROOT}/build/insncount'; os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.startswith(f'snes-{a.tag}.'): os.unlink(f'{out}/{f}')
    os.environ['SAVETEST_QEMU_ARGS'] = f'-plugin {HERE}/insncount.dylib,out={out}/snes-{a.tag}'
    e = run.Emu('snesbench-' + a.tag, files)
    try:
        time.sleep(a.warm); open(f'{out}/snes-{a.tag}.dump', 'w').close(); time.sleep(1.5)
        e.shot('snes-' + a.tag)
        time.sleep(a.span); open(f'{out}/snes-{a.tag}.dump', 'w').close(); time.sleep(1)
    finally:
        e.quit()
    print(f'window {out}/snes-{a.tag}.1.txt')


if __name__ == '__main__':
    main()
