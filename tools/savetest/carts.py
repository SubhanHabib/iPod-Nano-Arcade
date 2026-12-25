"""Test cartridges for tools/savetest/run.py, written here: no game data. Each one adds one to a
count in its battery memory ("count, 'S'"; anything else counts as 0) and then loops forever."""
import os, struct, subprocess, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
H = bytes.fromhex


def gb():
    r = bytearray(0x8000)
    r[0x100:0x104] = H('00c35001')
    r[0x134:0x13c] = b'SAVETEST'
    r[0x147:0x14a] = bytes([3, 0, 2])          # MBC1 with 8 KiB of battery RAM
    code = H('3e0aea0000 fa01a0fe532804afea00a0 fa00a03cea00a0 3e53ea01a0 18fe')
    r[0x150:0x150 + len(code)] = code
    c = 0
    for i in range(0x134, 0x14d):
        c = (c - r[i] - 1) & 255
    r[0x14d] = c
    return bytes(r)


def nes():
    prg = bytearray(0x8000)                    # MMC1, battery
    code = H('ad0160c953f005a9008d0060 ee0060 a9538d0160')
    code += b'\x4c' + struct.pack('<H', 0xc000 + len(code))
    prg[0x4000:0x4000 + len(code)] = code
    prg[0x7ffa:] = struct.pack('<3H', 0xc000, 0xc000, 0xc000)
    return b'NES\x1a' + bytes([2, 1, 0x12, 0]) + bytes(8) + bytes(prg) + bytes(0x2000)


def snes():
    r = bytearray(0x20000)                     # LoROM, 8 KiB of battery RAM
    code = H('78af010070c953f006a9008f000070 af0000701a8f000070 a9538f010070 80fe')
    r[:len(code)] = code
    r[0x7fc0:0x7fd5] = b'SAVE TEST'.ljust(21)
    r[0x7fd5:0x7fdc] = bytes([0x20, 2, 7, 3, 1, 0, 0])
    r[0x7fe0:0x8000] = struct.pack('<16H', *[0x8000] * 16)
    r[0x7fdc:0x7fe0] = H('ffff0000')
    s = sum(r) & 0xffff
    r[0x7fdc:0x7fe0] = struct.pack('<2H', s ^ 0xffff, s)
    return bytes(r)


def sms():
    r = bytearray(0x20000)                     # Sega mapper RAM at 0x8000
    code = H('f331f0df3e0832fcff 3a0180fe532804af320080 3a00803c320080 3e53320180 18fe')
    r[:len(code)] = code
    r[0x66:0x68] = H('ed45')                   # Pause is an NMI: return
    r[0x7ff0:0x8000] = b'TMR SEGA' + bytes([0, 0, 0, 0, 0, 0, 0, 0x4f])
    return bytes(r)


def md():
    r = bytearray(0x20000)                     # RAM on odd bytes from 0x200001
    r[:0x100] = struct.pack('>64I', 0xffff00, *[0x200] * 63)
    r[0x100:0x110] = b'SEGA MEGA DRIVE '
    r[0x120:0x129] = b'SAVE TEST'
    r[0x1a0:0x1b0] = struct.pack('>4I', 0, 0x1ffff, 0xff0000, 0xffffff)
    r[0x1b0:0x1bc] = b'RA\xf8\x20' + struct.pack('>2I', 0x200001, 0x203fff)
    r[0x1f0:0x1f3] = b'JUE'
    code = H('0c39005300200003 6706 423900200001 523900200001 13fc005300200003 60fe')
    r[0x200:0x200 + len(code)] = code
    return bytes(r)


def gba(kind):
    with tempfile.TemporaryDirectory() as d:
        ld = os.path.join(d, 'l.ld'); elf = os.path.join(d, 'g.elf'); out = os.path.join(d, 'g.bin')
        open(ld, 'w').write('SECTIONS{.t 0x08000000:{*(.start)*(.text*)*(.rodata*)} .b 0x03000000(NOLOAD):{*(.bss*)}}')
        subprocess.check_call(['arm-none-eabi-gcc', '-marm', '-mcpu=arm7tdmi', '-O1', '-ffreestanding', '-nostdlib',
                               f'-DTYPE={kind}', '-T', ld, os.path.join(HERE, 'gba.c'), '-o', elf])
        subprocess.check_call(['arm-none-eabi-objcopy', '-O', 'binary', elf, out])
        b = open(out, 'rb').read()
    b = bytearray(b.ljust(0x20000, b'\0'))
    b[0xa0:0xac] = b'SAVETEST'.ljust(12, b'\0'); b[0xac:0xb0] = b'ZZZE'; b[0xb2] = 0x96
    b[0xbd] = (-(0x19 + sum(b[0xa0:0xbd]))) & 255
    return bytes(b)


def mips(asm, big):
    """Assemble position-independent MIPS (needs LLVM: brew install llvm)."""
    llvm = os.environ.get('LLVM', '/opt/homebrew/opt/llvm/bin') + '/'
    with tempfile.TemporaryDirectory() as d:
        open(d + '/a.s', 'w').write('.set noreorder\n.set noat\n.text\n' + asm)
        subprocess.check_call([llvm + 'llvm-mc', f'-triple=mips{"" if big else "el"}-unknown-elf', '-mcpu=mips2' if big else '-mcpu=mips1',
                               '-filetype=obj', d + '/a.s', '-o', d + '/a.o'])
        subprocess.check_call([llvm + 'llvm-objcopy', '-O', 'binary', '-j', '.text', d + '/a.o', d + '/a.bin'])
        return open(d + '/a.bin', 'rb').read()


# N64: the whole test is the cartridge's boot code (ROM 0x40), which the console runs at 0xA4000040.
# s0 = a buffer in RAM (uncached), s1 = its physical address, a0/a1 = arguments.
N64_START = '''
    lui $s0, 0xa030
    lui $s1, 0x0030
    lui $s2, 0xa440          # picture: 320x240, so frames are counted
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
'''
N64_COUNT = '''
    lbu $t1, {p}+1($s0)
    li $t0, 0x53
    beq $t1, $t0, 1f
    lbu $t2, {p}($s0)
    move $t2, $zero
1:  addiu $t2, $t2, 1
    sb $t2, {p}($s0)
    sb $t0, {p}+1($s0)
'''
N64_END = '''
9:  b 9b
    nop
pi: lui $t0, 0xa460            # a0 = register (8: RAM to cartridge, 12: back), a1 = bytes - 1
    sw $s1, 0($t0)
    lui $t1, 0x0800
    sw $t1, 4($t0)
    addu $t1, $t0, $a0
    sw $a1, 0($t1)
piw: lui $t0, 0xa460
2:  lw $t1, 16($t0)
    andi $t1, $t1, 3
    bnez $t1, 2b
    nop
    jr $ra
    nop
si: lui $t0, 0xa480            # a0 = register (16: RAM to PIF, 4: back)
    sw $s1, 0($t0)
    addu $t1, $t0, $a0
    lui $t2, 0x1fc0
    ori $t2, $t2, 0x07c0
    sw $t2, 0($t1)
3:  lw $t1, 24($t0)
    andi $t1, $t1, 3
    bnez $t1, 3b
    nop
    jr $ra
    nop
fl: lui $t0, 0xa801            # a0 = flash command
    sw $a0, 0($t0)
    b piw
    nop
'''


def call(f, a0, a1=0):
    return f'    lui $a0, {a0 >> 16}\n    ori $a0, $a0, {a0 & 0xffff}\n    li $a1, {a1}\n    bal {f}\n    nop\n'


def put(data):
    """Store a 64-byte command block for the PIF in the buffer."""
    data = data.ljust(63, b'\0') + b'\1'
    return ''.join(f'    lui $t0, {a}\n    ori $t0, $t0, {b}\n    sw $t0, {i * 4}($s0)\n'
                   for i, (a, b) in enumerate(struct.iter_unpack('>HH', data)))


def n64(kind):
    count = lambda p: N64_COUNT.format(p=p)
    if kind == 'sra':
        body = call('pi', 12, 7) + count(0) + call('pi', 8, 7)
    elif kind == 'fla':
        body = call('fl', 0xf0000000) + call('pi', 12, 127) + count(0) + call('fl', 0x4b000000) + call('fl', 0x78000000) + \
            call('fl', 0xb4000000) + call('pi', 8, 127) + call('fl', 0xa5000000)
    else:
        if kind == 'eep':                      # channel 4: read block 0, then write it
            rd = H('00000000 02080400') + b'\xff' * 8 + b'\xfe'; wr = H('00000000 0a010500') + bytes(8) + H('fffe'); p = 8
        else:                                  # controller 1's pak: 32 bytes at 0x500
            rd = H('0321020500') + b'\xff' * 33 + b'\xfe'; wr = H('2301030500') + bytes(32) + H('fffe'); p = 5
        body = put(rd) + call('si', 16) + call('si', 4) + count(p) + '    move $s3, $t2\n' + put(wr) + \
            f'    sb $s3, {p}($s0)\n    li $t0, 0x53\n    sb $t0, {p + 1}($s0)\n' + call('si', 16) + call('si', 4)
    code = mips(N64_START + body + N64_END, True)
    assert len(code) <= 0xfc0
    r = bytearray(0x100000)
    r[:16] = H('80371240 0000000f 80000400 00001444')
    r[0x20:0x34] = b'SAVE TEST'.ljust(20)
    r[0x3b:0x3f] = b'NZZE'
    r[0x40:0x40 + len(code)] = code
    return bytes(r)


# PlayStation: a disc with one program that uses the BIOS's memory card files.
PS1_MAIN = '''
    lui $s0, 0x8001            # name at +0x1000, buffer at +0x2000
    addiu $s1, $s0, 0x1000
    addiu $s2, $s0, 0x2000
    move $s4, $zero
    li $a0, 1                  # InitCARD
    bal bios
    li $t1, 0x4a
    move $a0, $s1              # open to read
    li $a1, 1
    bal bios
    li $t1, 0x32
    bltz $v0, 1f
    move $s3, $v0
    move $a0, $s3
    move $a1, $s2
    li $a2, 128
    bal bios
    li $t1, 0x34
    move $a0, $s3
    bal bios
    li $t1, 0x36
    lbu $t1, 1($s2)
    li $t0, 0x53
    bne $t1, $t0, 2f
    nop
    lbu $s4, 0($s2)
    b 2f
    nop
1:  move $a0, $s1              # make a file of one block
    lui $a1, 1
    ori $a1, $a1, 0x200
    bal bios
    li $t1, 0x32
    move $a0, $v0
    bal bios
    li $t1, 0x36
2:  addiu $s4, $s4, 1
    sb $s4, 0($s2)
    li $t0, 0x53
    sb $t0, 1($s2)
    move $a0, $s1              # open to write
    li $a1, 2
    bal bios
    li $t1, 0x32
    move $s3, $v0
    move $a0, $s3
    move $a1, $s2
    li $a2, 128
    bal bios
    li $t1, 0x35
    move $a0, $s3
    bal bios
    li $t1, 0x36
9:  b 9b
    nop
bios: li $t2, 0xb0
    jr $t2
    nop
'''
PS1_NAME = b'BESAVE-00000TEST'


def ps1(name):
    code = bytearray(0x3000)
    m = mips(PS1_MAIN, False)
    code[:len(m)] = m
    code[0x1000:0x1000 + 5 + len(PS1_NAME)] = b'bu00:' + PS1_NAME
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
    sec = {22: rec(b'\0', 22, 2048, 1) + rec(b'\1', 22, 2048, 1) + rec(b'MAIN.EXE;1', 24, len(exe)) + rec(b'SYSTEM.CNF;1', 23, len(cnf)),
           23: cnf, 17: b'\xffCD001\1', 18: b'\1\0' + struct.pack('<IH', 22, 1) + b'\0\0', 20: b'\1\0' + struct.pack('>IH', 22, 1) + b'\0\0'}
    pvd = bytearray(2048)
    pvd[:8] = b'\1CD001\1\0'; pvd[8:40] = b'PLAYSTATION'.ljust(32); pvd[40:72] = b'SAVETEST'.ljust(32)
    pvd[80:88] = both('I', 200); pvd[120:132] = both('H', 1) + both('H', 1) + both('H', 2048)
    pvd[132:140] = both('I', 10); pvd[140:144] = struct.pack('<I', 18); pvd[148:152] = struct.pack('>I', 20)
    pvd[156:190] = sec[22][:34]
    sec[16] = bytes(pvd)
    for i in range(0, len(exe), 2048):
        sec[24 + i // 2048] = exe[i:i + 2048]
    out = bytearray()
    bcd = lambda v: v // 10 << 4 | v % 10
    for lba in range(200):
        a = lba + 150
        out += b'\0' + b'\xff' * 10 + b'\0' + bytes([bcd(a // 4500), bcd(a // 75 % 60), bcd(a % 75), 2]) + \
            H('0000080000000800') + sec.get(lba, b'').ljust(2048, b'\0') + bytes(280)
    base = os.path.basename(name)
    return {name + '.bin': bytes(out),
            name + '.cue': f'FILE "{base}.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n'.encode()}


def ps1_card(n):
    c = bytearray(0x20000)
    c[:2] = b'MC'
    for i in range(1, 16):
        c[i * 128] = 0xa0; c[i * 128 + 8] = c[i * 128 + 9] = 0xff
    c[128:138] = H('51000000002000000000'); c[136:138] = b'\xff\xff'
    c[138:138 + len(PS1_NAME)] = PS1_NAME
    for i in range(16):
        x = 0
        for b in c[i * 128:i * 128 + 127]:
            x ^= b
        c[i * 128 + 127] = x
    c[0x2000] = n; c[0x2001] = 0x53
    return bytes(c)
