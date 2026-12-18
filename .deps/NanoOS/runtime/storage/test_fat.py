#!/usr/bin/env python3
"""FAT32 volumes made by independent tools (newfs_msdos + mtools) with 512- and 4096-byte
sectors, fragmented files and long names, behind an MBR at the nano's disk prefix."""
from pathlib import Path
import hashlib,os,random,struct,subprocess,tempfile
HERE=Path(__file__).resolve().parent;PREFIX=0xc040<<12
ENV=dict(os.environ,MTOOLS_SKIP_CHECK='1')
def run(*a,**k):
 r=subprocess.run([str(x) for x in a],env=ENV,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,**k)
 assert not r.returncode,(a,r.stdout);return r.stdout
def mbr(unit,start,size,kind,entry=0):
 b=bytearray(unit);b[446+entry*16+4]=kind;b[446+entry*16+8:446+entry*16+16]=struct.pack('<II',start//unit,size//unit);b[510:512]=b'\x55\xaa';return b
def rb(rnd,n):return rnd.getrandbits(8*n).to_bytes(n,'little') if n else b''
def volume(tmp,sector,spc,size):
 rnd=random.Random(sector*100+spc);img=tmp/'vol.img';img.write_bytes(b'')
 with open(img,'r+b') as f:f.truncate(size)
 run('newfs_msdos','-F','32','-S',sector,'-c',spc,'-s',size//sector,'-h',16,'-u',63,'-v','IPOD',img)
 src=tmp/'src';src.mkdir();truth={}
 def put(path,data,also_truth=True):
  p=src/'f';p.write_bytes(data);run('mcopy','-i',img,'-o',p,'::'+path)
  if also_truth:truth[path]=data
 for d in ('/Apps','/Apps/Data','/Apps/Data/Arcade','/Apps/Data/Arcade/GBA','/Apps/Data/Arcade/NES','/iPod_Control'):run('mmd','-i',img,'::'+d)
 put('/Apps/Data/Arcade/kernel.bin',rb(rnd,200001));put('/Apps/Data/Arcade/empty.txt',b'');put('/README.TXT',b'hello')
 cluster=sector*spc
 for i in range(120):put(f'/Apps/Data/Arcade/NES/hole {i}.nes',rb(rnd,cluster*(1+i%3)))
 for i in range(0,120,2):run('mdel','-i',img,f'::/Apps/Data/Arcade/NES/hole {i}.nes');truth.pop(f'/Apps/Data/Arcade/NES/hole {i}.nes')
 # fill the rest so the next file must use the holes' clusters
 free=int(run('minfo','-i',img,'::').split('free clusters=')[1].split()[0])
 filler=tmp/'fill';filler.write_bytes(b'\xee'*(cluster*(free-100)));run('mcopy','-i',img,filler,'::/filler.bin')
 put('/Apps/Data/Arcade/GBA/Frag Game (USA).gba',rb(rnd,cluster*90-77))
 run('mdel','-i',img,'::/filler.bin')
 put('/Apps/Data/Arcade/GBA/'+'Very long name '*13+'x.gba',rb(rnd,12345))
 put('/Apps/Data/Arcade/GBA/short.gb',rb(rnd,513))
 return img,truth
def main():
 build=HERE/'build';build.mkdir(exist_ok=True);exe=build/'test_fat';srcs=[HERE/f for f in ('hfs.c','fat.c','partition.c')]
 run('cc','-std=c99','-D_DARWIN_C_SOURCE','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',HERE/'test_fat.c',*srcs,'-o',exe)
 def tree(p,prefix=PREFIX):
  r=subprocess.run([exe,p,str(prefix),'tree'],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True);assert not r.returncode,r.stderr
  return {a:(int(b),c) for a,b,c in (l.split('\t') for l in r.stdout.splitlines())},r.stderr
 for sector,spc,size in ((512,1,40<<20),(512,8,300<<20),(4096,1,280<<20),(4096,4,1100<<20)):
  with tempfile.TemporaryDirectory(dir=build) as t:
   t=Path(t);img,truth=volume(t,sector,spc,size);want={k:(len(v),hashlib.sha256(v).hexdigest()) for k,v in truth.items()}
   vol=img.read_bytes();disk=t/'disk.img';start=63*sector
   def make(head,at,body=vol,prefix=PREFIX):
    with open(disk,'wb') as f:f.seek(prefix);f.write(head);f.seek(prefix+at);f.write(body)
   make(mbr(sector,start,len(vol),0x0b),start);got,note=tree(disk);assert got==want,set(got)^set(want);assert 'yes' in note,note
   make(mbr(sector,start,len(vol)+(64<<20),0x0c,1),start);assert tree(disk)[0]==want       # second entry, table larger than disk
   make(b'',0);assert tree(disk)[0]==want                                                  # no partition table
   make(mbr(sector,start,len(vol),0x0c),start,prefix=256<<20);assert tree(disk,256<<20)[0]==want  # another place
   head=mbr(sector,start,len(vol),0x0e);make(head,start);assert tree(disk)[0]==want
   for blank in (0,1):                                                                     # a boot template beside the table
    h=bytearray(head);h[:90]=vol[:90]
    if blank:h[36:40]=h[44:48]=bytes(4)
    make(h,start);assert tree(disk)[0]==want
   # second FAT copy current (mirroring off), first one wiped
   b=bytearray(vol);rsv,fatsz=struct.unpack_from('<H',b,14)[0],struct.unpack_from('<I',b,36)[0];b[40]=0x81
   b[rsv*sector:(rsv+fatsz)*sector]=bytes(fatsz*sector);make(mbr(sector,start,len(vol),0x0b),start,b);assert tree(disk)[0]==want
   def reject(edit):
    c=bytearray(vol);edit(c);make(mbr(sector,start,len(vol),0x0b),start,c);run(exe,disk,PREFIX,'reject')
   fat=rsv*sector
   reject(lambda c:c.__setitem__(slice(fat+12,fat+fatsz*sector),b'\0'*(fatsz*sector-12)))   # chains end in free clusters
   reject(lambda c:[struct.pack_into('<I',c,fat+k*4,k) for k in range(3,fatsz*sector//4)])  # every chain loops
   reject(lambda c:struct.pack_into('<I',c,44,0x0fffffff))                                  # root out of range
   reject(lambda c:struct.pack_into('<I',c,36,0x7fffffff))                                  # FAT larger than the disk
   make(mbr(sector,start,len(vol),0x83),start);run(exe,disk,PREFIX,'reject')
   print(f'ok {sector}-byte sectors, {sector*spc}-byte clusters: {len(want)} files; {note.strip()}')
 run('arm-none-eabi-gcc','-std=c99','-O2','-Wall','-Wextra','-Werror','-mcpu=cortex-a5','-mthumb','-mno-unaligned-access','-ffreestanding','-c',HERE/'fat.c','-o',build/'fat-arm.o')
 print('PASS FAT32')
if __name__=='__main__':main()
