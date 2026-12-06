"""Cold-launch each disc area independently, isolating failures and special scenes in the report."""
import argparse
import gc
import hashlib
import json
import re
import struct
import sys
from pathlib import Path
from PIL import Image

here = Path(__file__).resolve().parent
root = here.parents[2]
sys.path[:0] = [str(here), str(here.parent)]
from check import NAME, SHARED
from machine import NativeSurface

class Assets(dict):
    def get(self, key, default=None):
        if key in self:
            return super().get(key)
        if key.startswith('/Data/Crash/') and '..' not in key:
            file = args.data / key.removeprefix('/Data/Crash/')
            if file.is_file():
                return file.read_bytes()
        return default

def run(lid):
    m = NativeSurface('crash', Assets(), largest_block=2<<20, heap_blocks=[2<<20]*7, artifacts=args.artifacts)
    value = lambda s: int.from_bytes(m.u.mem_read(m.syms[s],4),'little')
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_LR,UC_ARM_REG_SP
    fail = []
    def record_failure(mu,*_):
        sp=mu.reg_read(UC_ARM_REG_SP)
        fail.append([hex(mu.reg_read(UC_ARM_REG_LR)-0x1000000)]+
                    [hex(x-0x1000000) for x in struct.unpack('<32I',mu.mem_read(sp,128)) if 0x1000000<x<0x1100000 and x&1])
    addr=m.syms['crash_fail'] & ~1
    m.u.hook_add(UC_HOOK_CODE,record_failure,begin=addr,end=addr)
    row = dict(level=lid, name=names.get(lid,'unlabelled disc area'))
    try:
        m.ticks(1)
        # QA entry only. Normal campaign progression is tested by verify.py.
        if lid != 0x19:
            m.u.mem_write(m.syms['next_lid'],struct.pack('<I',lid))
        observations = []
        for i in range(60):
            old=value('c1_ticks')
            while value('c1_ticks') == old:
                m.ticks(1,*([(43,168),(378,216)] if i>=35 else []))
            observations.append(struct.unpack('<12i',m.u.mem_read(m.syms['observation'],48)))
            if observations[-1][0] != lid:
                break
        rgb,w,h=m.rgb()
        image=Image.frombytes('RGB',(w,h),rgb)
        image.save(args.output / f'{lid:02x}.png')
        row.update(entered=observations[0][0]==lid, final_level=observations[-1][0], ticks=len(observations),
                   actor=bool(observations[-1][1]), position_start=observations[34][2:5] if len(observations)>34 else None,
                   position_end=observations[-1][2:5], triangles=value('gpu_triangles'), peak_heap=value('peak_heap'),
                   native_ops=value('gool_native_steps') if 'gool_native_steps' in m.syms else None,
                   capture_sha256=hashlib.sha256(rgb).hexdigest())
    except Exception as error:
        row.update(error=str(error),game_error=value('crash_error'),native_missing=hex(value('gool_missing_word')) if 'gool_missing_word' in m.syms else None, failure_addresses=fail,tick=value('c1_ticks'),peak_heap=value('peak_heap'))
    finally:
        release=int.from_bytes(m.u.mem_read(SHARED+36,4),'little')
        if release:
            m.call(release)
        m.panel.api.CGLSetCurrentContext(None)
        m.panel.api.CGLReleaseContext(m.panel.ctx)
    return row

p=argparse.ArgumentParser(description=__doc__)
p.add_argument('artifacts',type=Path);p.add_argument('data',type=Path);p.add_argument('output',type=Path)
p.add_argument('levels',nargs='*',type=lambda value:int(value,16))
args=p.parse_args()
args.output.mkdir(parents=True,exist_ok=True)
NAME['crash']='Native Crash'
names={int(v,16):k for k,v in re.findall(r'#define LID_(\w+)\s+(0x[0-9A-Fa-f]+)',(root/'.deps/crash-c1/src/common.h').read_text())}
rows=[]
for lid in args.levels or sorted(int(d.name,16) for d in args.data.iterdir() if d.is_dir()):
    row=run(lid)
    rows.append(row)
    print(json.dumps(row),flush=True)
    (args.output/'levels.json').write_text(json.dumps(rows,indent=2)+'\n')
    gc.collect()
