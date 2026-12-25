#!/usr/bin/env python3
"""emu-files.py -- build the RAM images that boot Arcade in NanoEmu without the iPod disk.

NanoOS reads only HFS+ volumes, and NanoEmu's disk (the snap6 dump, if you have it) is
FAT32, so emulator builds of the kernel, the front end and the cores read every file from
a table in RAM at 0x0c000000 instead (NanoOS sdk/src/nano_fs.c NANO_EMU_FILES_ADDR,
src/game.c NANOOS_EMU_FILES). NanoEmu maps 64 MB of RAM there with -M nano7,extra-dram=2.

  emu-files.py ROOT -o OUTDIR [--frontend /Apps/Data/Arcade/game.bin]
               [--settings /Apps/Data/Arcade/settings.bin] [--log-cap 65536]

ROOT is a host folder laid out like the iPod's disk (ROOT/Apps/Data/Arcade/game.bin,
ROOT/Data/GameBoy/Games/00/cart.bin, ...). Every regular file under it goes in the table
with its path from ROOT ("/Apps/Data/Arcade/game.bin"). Hidden files (".*") are skipped.

Writes to OUTDIR:
  nemu.bin     the file table, loaded at 0x0c000000:
               u32 "NEMU", count, log_off, log_cap; count x {char path[120]; u32 off, size};
               file bytes (4-byte aligned); at log_off a u32 byte count, then the open log
               ("+path\\n" found, "-path\\n" missing) that nano_fs.c appends to.
  boot.bin     the chainloader's handoff block (struct n7_handoff), loaded at 0x22009000
  stage.bin    struct nboot_game plus a copy of the front end's game.bin, loaded at
               STAGE_ADDR: what the Arcade launcher leaves in RAM before it starts the
               kernel (NanoOS src/gameabi.h)
  load-args    the QEMU arguments that load all three, one per line

settings.bin: the front end keeps its settings in that file's bytes in the table
({u32 "EMSV", u32 len, blob}), so they last as long as the emulator runs. If ROOT has no
settings.bin, a zero-filled 32 KiB one is added (the launcher does the same on the iPod). The
same goes for /Data/ArcadeSaves.bin, where games save.
"""
import argparse
import os
import struct
import sys

NEMU_ADDR = 0x0c000000
NEMU_CAP = 64 << 20          # extra-dram=2: 64 MB
HANDOFF_ADDR = 0x22009000    # N7_HANDOFF_ADDR
STAGE_ADDR = 0x09000000      # in [MM_STAGE 0x08800000, MM_GAME 0x0b000000), clear of RetailOS's BT blob
NBOOT_CHUNKS = 64
SETTINGS_BYTES = 32 << 10
SAVES = ('/Data/ArcadeSaves.bin', 12 * 0x24000)   # nano_saves.h: where games save
PATH_MAX = 120


def walk(root):
    out = []
    for d, dirs, files in os.walk(root):
        dirs[:] = sorted(x for x in dirs if not x.startswith('.'))
        for f in sorted(files):
            if f.startswith('.'):
                continue
            host = os.path.join(d, f)
            if not os.path.isfile(host):
                continue
            rel = '/' + os.path.relpath(host, root).replace(os.sep, '/')
            out.append((rel, host))
    return out


def build_table(files, log_cap):
    count = len(files)
    pos = 16 + 128 * count
    entries, blobs = [], []
    for path, data in files:
        p = path.encode('utf-8')
        if len(p) >= PATH_MAX:
            sys.exit(f'emu-files: path too long for the table (max {PATH_MAX - 1} bytes): {path}')
        pos = (pos + 3) & ~3
        entries.append(p.ljust(PATH_MAX, b'\0') + struct.pack('<II', pos, len(data)))
        blobs.append((pos, data))
        pos += len(data)
    log_off = (pos + 3) & ~3
    total = log_off + log_cap
    if total > NEMU_CAP:
        sys.exit(f'emu-files: {total} bytes do not fit the 64 MB at 0x0c000000')
    img = bytearray(total)
    struct.pack_into('<4I', img, 0, 0x554d454e, count, log_off, log_cap)
    for i, e in enumerate(entries):
        img[16 + 128 * i:16 + 128 * (i + 1)] = e
    for off, data in blobs:
        img[off:off + len(data)] = data
    return img


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('root')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--frontend', default='/Apps/Data/Arcade/game.bin')
    ap.add_argument('--settings', default=None, help='default: settings.bin next to the front end')
    ap.add_argument('--log-cap', type=int, default=65536)
    a = ap.parse_args()

    files = [(p, open(h, 'rb').read()) for p, h in walk(a.root)]
    paths = {p for p, _ in files}
    settings = a.settings or a.frontend.rsplit('/', 1)[0] + '/settings.bin'
    if settings not in paths:
        files.append((settings, bytes(SETTINGS_BYTES)))
    if SAVES[0] not in paths:
        files.append((SAVES[0], bytes(SAVES[1])))
    fe = next((d for p, d in files if p == a.frontend), None)
    if fe is None:
        sys.exit(f'emu-files: no front end at {a.root}{a.frontend}')
    magic, _abi, _load, size = struct.unpack_from('<4I', fe, 0)
    if magic != 0x314d474e or size != len(fe):   # "NGM1"
        sys.exit(f'emu-files: {a.frontend} is not a packed NGM1 game.bin')

    os.makedirs(a.out, exist_ok=True)
    table = build_table(files, a.log_cap)
    open(os.path.join(a.out, 'nemu.bin'), 'wb').write(table)

    # struct nboot_game: magic "NGLD", version 1, size, nchunks, chunk[64] {addr, len}; then the image
    img_addr = STAGE_ADDR + 0x1000
    nboot = struct.pack('<4I', 0x444c474e, 1, len(fe), 1) + struct.pack('<2I', img_addr, len(fe))
    nboot = nboot.ljust(16 + 8 * NBOOT_CHUNKS, b'\0')
    stage = nboot.ljust(0x1000, b'\0') + fe
    if img_addr + len(fe) > 0x0b000000:
        sys.exit('emu-files: the front end is too big for the staging area')
    open(os.path.join(a.out, 'stage.bin'), 'wb').write(stage)
    # struct n7_handoff (probe/chainloader/handoff.h)
    boot = struct.pack('<10I', 0x4c43374e, 1, 0x08000000, 0x04000000, 0x08000000,
                       STAGE_ADDR, 16 + 8 * NBOOT_CHUNKS, 0, 0x3c800000, 0x3ce00000)
    open(os.path.join(a.out, 'boot.bin'), 'wb').write(boot)

    out = os.path.abspath(a.out)
    with open(os.path.join(a.out, 'load-args'), 'w') as f:
        for name, addr in (('nemu.bin', NEMU_ADDR), ('boot.bin', HANDOFF_ADDR), ('stage.bin', STAGE_ADDR)):
            f.write(f'loader,file={out}/{name},addr=0x{addr:08x},force-raw=on\n')
    print(f'emu-files: {len(files)} files, table {len(table)} bytes; front end {a.frontend} ({len(fe)} bytes)')
    for p, d in files:
        print(f'  {len(d):>10}  {p}')


if __name__ == '__main__':
    main()
