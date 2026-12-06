"""Compile every discovered code range of the two PAL executables into Nano ARM modules.

Input is the user-supplied PAL disc CUE or its privately extracted executable pair.
Only the resulting page digests belong in the corresponding test runtime.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
PAGE = 1024
PACK = runpy.run_path(str(HERE.parent / "pack-elf.py"))["pack"]


def operation(w):
    op, rs, rt, rd, sh, fn = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w & 63
    u = w & 65535
    s = u if u < 32768 else u - 65536
    r = lambda i: f"r->GPR.r[{i}]" if i else "0u"
    x, y = r(rs), r(rt)
    imm = {9: f"{x}+{s & 0xffffffff}u", 10: f"(s32){x}<{s}", 11: f"{x}<{s & 0xffffffff}u",
           12: f"{x}&{u}u", 13: f"{x}|{u}u", 14: f"{x}^{u}u", 15: f"{u << 16}u"}
    alu = {0:f"{y}<<{sh}",2:f"{y}>>{sh}",3:f"(s32){y}>>{sh}",4:f"{y}<<({x}&31)",
           6:f"{y}>>({x}&31)",7:f"(s32){y}>>({x}&31)",33:f"{x}+{y}",35:f"{x}-{y}",
           36:f"{x}&{y}",37:f"{x}|{y}",38:f"{x}^{y}",39:f"~({x}|{y})",
           42:f"(s32){x}<(s32){y}",43:f"{x}<{y}"}
    expr = alu.get(fn) if op == 0 else imm.get(op)
    if expr is not None:
        dest = rd if op == 0 else rt
        return f"assign(r,{dest},{expr});" if dest else ""
    table, index = ("special", fn) if not op else ("basic", op)
    return f"api->{table}[{index}](r,word);"


def specializations(base, ops, starts):
    compile_block = runpy.run_path(str(HERE.parent/"compile-disc.py"))["block"]
    routines, dispatch, occupied = [], [], set()
    for start in sorted(starts):
        if start & -PAGE != base:
            continue
        i=(start-base)//4
        for _ in range(8):
            if i in occupied or i not in ops:
                break
            words=[]
            while i+len(words) in ops and len(words)<18:
                words.append(ops[i+len(words)])
            if not words:
                break
            translated=compile_block(base+i*4,words)
            if not translated:
                break
            n, code=translated
            if n<3:
                break
            occupied.update(range(i,i+n))
            routines.append(code)
            checks=' && '.join(f'text[{i+j}]=={w}u' for j,w in enumerate(words[:n]))
            dispatch.append(f'if (i=={i} && !prepared && budget>={n} && !r->dloadReg[0] && !r->dloadReg[1] && {checks}) '
                            +'{'+f'unsigned n=b{base+4*i:x}(r,text+i,r->pc); if(n) {{ budget-=n; goto again; }}'+'}')
            i+=n
    return routines,dispatch


def translate(item):
    base, ops, out, starts = item
    blocks, fast = specializations(base,ops,starts) if starts else ([],[])
    # Addresses share generated Thumb routines when the target operation and
    # operands are identical. Store each routine once per page so the working
    # set stays in RAM during gameplay.
    routines = {}
    targets = []
    for i in range(PAGE // 4):
        if i in ops:
            code = operation(ops[i])
            label = routines.setdefault(code, f"op{len(routines)}")
        else:
            label = "miss"
        targets.append(f"&&{label}-&&origin")
    # The PAL game patches the immediate in this ADDIU.
    # Keep its opcode and both registers fixed, and take its signed operand
    # from the live instruction for every tempo the game selects.
    variable = {}
    if base <= 0x57ec4 < base + PAGE:
        i = (0x57ec4 - base) // 4
        assert ops[i] == 0x240b00ef
        variable[i] = "assign(r,11,(u32)(s32)(s16)word);"
    expected = [f"{ops.get(i, 0)}u" for i in range(PAGE // 4)]
    lines = ['#include "page.h"', *(['#include "../block-runtime.h"']+blocks if blocks else []),
             'unsigned entry(psxRegisters *r,const struct page_api *api,const u32 *text,unsigned budget){',
             'static const short offsets[]={' + ','.join(targets) + '};',
             'static const u32 original[]={' + ','.join(expected) + '};',
             'unsigned prepared=budget>>31; budget&=0x7fffffffu; unsigned start=budget, i; u32 word;',
             'origin: i=((r->pc>>2)-prepared)&255; word=text[i];', *fast,
             *[f'if (i=={i} && (word>>16)==0x240bu) {{ if(!prepared) prepare(r,word); {action} goto next; }}' for i,action in variable.items()],
             'if (word!=original[i] || offsets[i]==&&miss-&&origin) goto miss;',
             'if(!prepared) prepare(r,word);',
             'goto *(&&origin+offsets[i]);']
    for statement,label in routines.items():
        lines.extend([label + ':', statement, 'goto next;'])
    lines.extend(['next: --budget;', 'again:',
                  f'if (budget && !r->stop && (r->pc&0x1ffffc00u)=={base}u && r->pc!=api->wait_pc) goto origin;',
                  'miss: return start-budget;', '}'])
    with tempfile.TemporaryDirectory(dir=out) as temp:
        tmp=Path(temp)
        c=tmp/'page.c'; elf=tmp/'page.elf'
        c.write_text('\n'.join(lines))
        subprocess.run(['arm-none-eabi-gcc','-Os','-mthumb','-mcpu=cortex-a5','-mfloat-abi=soft',
                        '-ffreestanding','-mword-relocations','-fno-pic','-nostdlib','-I'+str(HERE),
                        '-Wl,--build-id=none,-q,-Ttext=0,-e,entry',str(c),'-o',str(elf)],check=True)
        file=out/f'{base>>10:04x}.arm'
        PACK(elf,file)
        blob=file.read_bytes()
    return base,len(ops),len(blob),sha256(blob).hexdigest()


TITLES = {
    "SLES_036.65": "c91685fa1f966eb78910c382031dd6095ff5ee3f3dae2ad3d15b9766dc521623",
    "NORDIC2.GAM": "c1f8f8653ebc64efea5d340390137936b1f77882b10d259426a0b6b66fdaa09d",
}


def disc_programs(source):
    if source.is_dir():
        return {name:(source/name).read_bytes() for name in TITLES}
    track = runpy.run_path(str(HERE.parents[1]/"prepare-disc.py"))["track_path"](source)
    found={}
    with track.open("rb") as disc:
        def read(lba, size):
            result=bytearray()
            for i in range((size+2047)//2048):
                disc.seek((lba+i)*2352+24)
                data=disc.read(2048)
                if len(data)!=2048: raise ValueError("Truncated PS1 disc")
                result.extend(data)
            return bytes(result[:size])
        volume=read(16,2048)
        if volume[:7]!=b"\x01CD001\x01": raise ValueError("Expected a single-track ISO 9660 data disc")
        root, length=struct.unpack_from("<I",volume,158)[0],struct.unpack_from("<I",volume,166)[0]
        if length>2*1024*1024: raise ValueError("Invalid disc directory")
        directory=read(root,length)
        for first in range(0,length,2048):
            pos=first; end=min(first+2048,length)
            while pos<end and directory[pos]:
                size=directory[pos]
                if size<34 or pos+size>end: raise ValueError("Invalid disc file record")
                record=directory[pos:pos+size];pos+=size
                name=record[33:33+record[32]].split(b";")[0].decode("ascii")
                if name in TITLES:
                    lba=struct.unpack_from("<I",record,2)[0];size=struct.unpack_from("<I",record,10)[0]
                    if size>2*1024*1024: raise ValueError("Invalid executable size")
                    found[name]=read(lba,size)
    return found


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images",type=Path);parser.add_argument("output",type=Path)
    parser.add_argument("--fast-blocks",action="store_true",help="Compile longer native runs at profiled entry points")
    args=parser.parse_args(); args.output.mkdir(parents=True,exist_ok=True)
    pages={}
    programs=disc_programs(args.images)
    for name,digest in TITLES.items():
        data=programs.get(name,b"")
        if sha256(data).hexdigest()!=digest or data[:8]!=b"PS-X EXE":
            raise ValueError(f"Expected the European SLES-03665 edition with a matching {name}")
        base,size=struct.unpack_from('<2I',data,24)
        base &= 0x1fffffff
        # A PS-X EXE text extent can contain data and unlabelled entry points.
        # Materialize every aligned address; an entry runs only when the CPU
        # fetches that PC and the live instruction agrees with the disc.
        if len(data)<2048+size or (base|size)&3:
            raise ValueError(f"Invalid PS-X EXE extent for {name}")
        for i,(word,) in enumerate(struct.iter_unpack('<I',data[2048:2048+size])):
            pc=base+4*i;bank=pc & -PAGE
            pages.setdefault(bank,{})[(pc-bank)//4]=word
    starts = json.loads((HERE.parent/'profiles.json').read_text())['SLES03665']['starts'] if args.fast_blocks else []
    with ThreadPoolExecutor(max_workers=6) as workers:
        rows=list(workers.map(translate,[(base,ops,args.output,starts) for base,ops in sorted(pages.items())]))
    (args.output/'pages.json').write_text(json.dumps(rows,indent=2))
    print(len(rows),"pages",sum(row[1] for row in rows),"instruction locations",sum(row[2] for row in rows),"bytes")
    with (args.output/'pages.inc').open('w') as f:
        for base,_,length,digest in rows:
            assert length <= 8192, "This page exceeds the Nano loader buffer"
            f.write('{0x%x,%d,{'%(base>>10,length)+','.join('0x'+digest[i:i+2] for i in range(0,64,2))+'}},\n')

if __name__ == '__main__':
    main()
