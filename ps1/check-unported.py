"""Import and cold-boot an original, unprofiled PS1 controller test from a MODE2 disc."""
import argparse
import os
import zipfile
import ctypes
import hashlib
import json
import runpy
import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from PIL import Image

here = Path(__file__).resolve().parent
root = here.parents[2]
arc = here.parent
sys.path.insert(0, str(arc))
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('--package',type=Path,default=arc/'build/NanoArcade.zip')
parser.add_argument('--other-pack',type=Path,default=root/'build/nano-disc-native/portable/Crash/native.hbapp')
args = parser.parse_args()
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)

def make_disc(work):
    iso = work / 'iso'
    roms = work / 'roms'
    iso.mkdir()
    roms.mkdir()
    # Use the existing original GPU test's drawing code. A BIOS joypad buffer
    # replaces its animation counter so that each game's pixel movement is input-driven.
    src = (here/'gpu-test.s').read_text()
    src = src.replace('_start:', '''_start:
    lui   $s3,0x8002
    addu  $a0,$s3,$zero
    ori   $a1,$zero,34
    addiu $a2,$s3,64
    ori   $a3,$zero,34
    ori   $t1,$zero,0x12
    jal   0xb0
    nop
    ori   $t1,$zero,0x13
    jal   0xb0
    nop''')
    src = src[:src.index('wait:')]+'''wait:
    ori   $t2,$zero,0x3fff
delay:
    addiu $t2,$t2,-1
    bne   $t2,$zero,delay
    nop
'''+src[src.index('    lui   $t0,0x0248'):]
    src = src.replace('    addiu $s2,$s2,2','''    lbu   $t2,0($s3)
    nop
    bne   $t2,$zero,wait
    nop
    lbu   $t2,2($s3)
    nop
    andi  $t1,$t2,0x20
    bne   $t1,$zero,left_test
    nop
    addiu $s2,$s2,2
left_test:
    andi  $t1,$t2,0x80
    bne   $t1,$zero,wait
    nop
    addiu $s2,$s2,-2''').replace('    andi  $s2,$s2,127','    andi  $s2,$s2,127')
    # Keep the moving triangle inside the 320-pixel canvas in either direction.
    src=src.replace('    ori   $t2,$zero,0x3fff','    andi  $s2,$s2,127\n    ori   $t2,$zero,0x3fff')
    (work/'pad.s').write_text(src)
    llvm=Path('/opt/homebrew/opt/llvm/bin')
    subprocess.run([llvm/'llvm-mc','-triple=mipsel-unknown-none','-mcpu=mips1','-filetype=obj',work/'pad.s','-o',work/'pad.o'],check=True)
    subprocess.run([llvm/'llvm-objcopy','-O','binary','--only-section=.text',work/'pad.o',work/'pad.bin'],check=True)
    subprocess.run([sys.executable,here/'wrap-exe.py',work/'pad.bin',iso/'TEST_000.01'],check=True)
    (iso/'SYSTEM.CNF').write_bytes(b'BOOT = cdrom:\\TEST_000.01;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n')
    subprocess.run(['hdiutil','makehybrid','-iso','-iso-volume-name','NANO_PAD','-o',work/'pad.iso',iso],check=True)
    # hdiutil emits unversioned ISO names. PS1 firmware looks up FILE;1.
    iso_file = work / 'pad.iso'
    image = bytearray(iso_file.read_bytes())
    root_start = 2048 * struct.unpack_from('<I',image,16*2048+158)[0]
    records = bytearray()
    pos = root_start
    while image[pos]:
        record = image[pos:pos+image[pos]]
        name = record[33:33+record[32]]
        if name not in (b'\0',b'\1'):
            name += b';1'
            record = record[:33] + name
            if len(record)%2:
                record.append(0)
            record[0],record[32] = len(record),len(name)
        records.extend(record)
        pos += image[pos]
    assert len(records)<2048
    image[root_start:root_start+2048] = records.ljust(2048,b'\0')
    iso_file.write_bytes(image)
    libchdr=root/'.deps/nano-pcsx/deps/libchdr'
    subprocess.run(['cc','-w','-dynamiclib',libchdr/'src/libchdr_cdrom.c','-o',work/'ecc.dylib'],check=True)
    ecc=ctypes.CDLL(str(work/'ecc.dylib')).ecc_generate
    lut=[]
    for i in range(256):
        for _ in range(8):
            i=(i>>1) ^ (0xd8018001 if i&1 else 0)
        lut.append(i)
    def bcd(i):return (i//10)*16+i%10
    with (work/'pad.iso').open('rb') as source,(roms/'Pad Lab.bin').open('wb') as dest:
        n=150
        while block:=source.read(2048):
            raw=bytearray(2352)
            raw[:16]=bytes([0]+[255]*10+[0,bcd(n//4500),bcd(n//75%60),bcd(n%75),2])
            raw[16:24]=bytes([0,0,8,0])*2
            raw[24:2072]=block
            edc=0
            for byte in raw[16:2072]:
                edc=lut[(edc^byte)&255]^(edc>>8)
            struct.pack_into('<I',raw,2072,edc)
            ecc((ctypes.c_ubyte*2352).from_buffer(raw))
            dest.write(raw)
            n+=1
    (roms/'Pad Lab.cue').write_text('FILE "Pad Lab.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
    return roms

def trial(data,wrong_pack=False):
    api=runpy.run_path(str(arc/'check-arcade.py'))
    disk=api['Disk'](data,args.package)
    if wrong_pack:
        disk['/Data/PS1/Games/00/native.hbapp']=wrong_pack
    m=api['Arcade'](disk,largest_block=4<<20,heap_blocks=[4<<20,2<<20,1<<20,512<<10,512<<10])
    m.choose('ps1')
    m.select_game(0)
    syms=m.module
    assert m.u.mem_read(syms['ps1_demo'],1)==b'\0'
    assert not m.word(syms['nano_native_table'])
    disc_id=bytes(m.u.mem_read(syms['CdromId'],10)).split(b'\0')[0].decode()
    assert disc_id=='TEST00001',disc_id
    def tick(count,*points):
        for _ in range(count):
            m.ticks(1,*points)
            m.now+=3257
    def capture(tag):
        data,w,h=m.rgb()
        game=m.u.mem_read(m.call(syms['retail_pixels']),320*240*2)
        Image.frombytes('RGB',(w,h),data).save(out/f'{tag}.png')
        return hashlib.sha256(game).hexdigest()
    tag='wrong-pack' if wrong_pack else 'no-pack'
    tick(50)
    first=capture(tag+'-idle')
    tick(6)
    assert first==capture(tag+'-idle2'), 'unexpected movement while idle'
    tick(12,(71,196))
    tick(4)
    right=capture(tag+'-right')
    assert right!=first, 'D-pad Right did not change the game'
    tick(6)
    assert right==capture(tag+'-released'), 'game continued moving after release'
    m.home()
    return dict(disc_id=disc_id,native_pack_loaded=False,idle=first,moved=right,home_released_allocations=True)

with TemporaryDirectory() as t:
    work=Path(t)
    roms=make_disc(work)
    data=work/'Data'
    # Exercise the importer actually shipped in the ZIP, with no ARM tools on PATH.
    tools = work / 'tools'
    with zipfile.ZipFile(args.package) as package:
        for name in package.namelist():
            if name.startswith('Native/') or name=='prepare-disc.py':
                package.extract(name,tools)
    import_command = [sys.executable,tools/'Native/compile-disc.py',roms/'Pad Lab.cue',data/'PS1','--library']
    env = dict(os.environ,PATH='/usr/bin:/bin')
    for _ in range(2):
        subprocess.run(import_command,env=env,check=True)
    assert (data/'PS1/library.txt').read_text().splitlines()==['Pad Lab']
    assert not (data/'PS1/Games/00/native.hbapp').exists()
    assert not (data/'PS1/Games/01').exists()
    clean=trial(data)
    wrong_pack = args.other_pack.read_bytes()
    pack_hash = hashlib.sha256(wrong_pack).hexdigest()
    profiles = json.loads((tools/'Native/profiles.json').read_text())
    title = next((game for game,p in profiles.items() if p['pack_sha256']==pack_hash),None)
    assert title, 'The negative test needs a valid, accepted pack for another disc'
    other=trial(data,wrong_pack)
    assert clean==other
    (out/'results.json').write_text(json.dumps(dict(no_pack=clean,wrong_pack=other,
        package_sha256=hashlib.sha256(args.package.read_bytes()).hexdigest(),other_disc=title,other_pack_sha256=pack_hash),indent=2)+'\n')
    print('PASS',clean,flush=True)
