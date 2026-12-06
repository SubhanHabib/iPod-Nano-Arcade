"""Attribute callback time to coarse emulator stages without tracing every ARM instruction."""
import argparse, collections, hashlib, json, runpy, sys, time
from pathlib import Path
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR
arc=Path(__file__).resolve().parents[1];sys.path.insert(0,str(arc))
from check import Machine
p=argparse.ArgumentParser();p.add_argument('game',choices=['Crash','Harry']);p.add_argument('checkpoint',type=Path)
p.add_argument('out',type=Path);p.add_argument('--baseline',type=Path);p.add_argument('--profile-only',action='store_true')
args=p.parse_args();root=arc.parents[1];api=runpy.run_path(str(arc/'check-library.py'))
cue=next(Path(x['file']) for x in json.loads((root/'build/nano-overnight/inventory.json').read_text()) if x['title'].startswith(args.game))
media=api['DiscImage'](api['DISC']['track_path'](cue))
m=Machine('ps1',media,largest_block=4<<20,heap_blocks=[2<<20,1<<20,512<<10,512<<10],artifacts=args.baseline)
identity=hashlib.sha256(media.index).hexdigest();points=api['LANDSCAPE']['ps1']
def trial(fast,instrument,n=100):
    api['checkpoint'](m,media,identity,0,args.checkpoint,restore=True)
    if 'nano_fast_video' in m.syms: m.u.mem_write(m.syms['nano_fast_video'],bytes([fast]))
    last=time.perf_counter(); stack=[]; timers=collections.Counter(); hits=collections.Counter(); return_hooks={}
    def mark():
        nonlocal last
        t=time.perf_counter();timers[stack[-1][0] if stack else 'frontend']+=t-last;last=t
    def leave(u,pc,size,data):
        if stack and stack[-1][1]==pc:
            mark()
            while stack and stack[-1][1]==pc:stack.pop()
    def enter(u,pc,size,label):
        mark();ret=u.reg_read(UC_ARM_REG_LR)&~1
        if ret not in return_hooks: return_hooks[ret]=u.hook_add(UC_HOOK_CODE,leave,begin=ret,end=ret)
        stack.append((label,ret));hits[label]+=1
    hooks=[]
    if instrument:
        labels=[('retro_run','core bookkeeping'),('intExecute','CPU and unclassified hardware'),('SPUasync','sound'),('renderer_do_cmd_list','GPU commands'),('_read','disc reads'),('video','video copy'),('vout_flip','core video output'),('overlay','controller drawing')]
        # Learn indirect call sites in a first pass. Install all probes before
        # translation for the timed replay (including multiple tail calls).
        sites=set()
        for key,label in labels:
            if key in m.syms:
                pc=m.syms[key]&~1
                hooks.append(m.u.hook_add(UC_HOOK_CODE,lambda u,*_:sites.add(u.reg_read(UC_ARM_REG_LR)&~1),begin=pc,end=pc))
        m.u.ctl_flush_tb()
        for f in range(1,n+1):
            keys=(['up','cross'] if 28<=f%100<46 else ['up']) if args.game=='Crash' else ['right']
            m.ticks(1,*(points[k] for k in keys));m.now+=3257
        for h in hooks: m.u.hook_del(h)
        hooks.clear()
        api['checkpoint'](m,media,identity,0,args.checkpoint,restore=True)
        if 'nano_fast_video' in m.syms: m.u.mem_write(m.syms['nano_fast_video'],bytes([fast]))
        for ret in sites:return_hooks[ret]=m.u.hook_add(UC_HOOK_CODE,leave,begin=ret,end=ret)
        for key,label in labels:
            if key in m.syms:
                pc=m.syms[key]&~1;hooks.append(m.u.hook_add(UC_HOOK_CODE,enter,label,begin=pc,end=pc))
        m.u.ctl_flush_tb()
    ptr=m.call(m.syms['retail_pixels']);start=time.perf_counter();total=0
    h=hashlib.sha256();display=hashlib.sha256();reads=media.reads
    for f in range(1,n+1):
        keys=(['up','cross'] if 28<=f%100<46 else ['up']) if args.game=='Crash' else ['right']
        last=time.perf_counter()
        m.ticks(1,*(points[k] for k in keys));mark();total+=last-(start if f==1 else tick)
        if stack: raise ValueError(('unbalanced profiler',stack))
        m.now+=3257
        h.update(m.u.mem_read(ptr,320*240*2));display.update(m.u.mem_read(0x2200000,432*240*4))
        tick=time.perf_counter()
    for hook in hooks+list(return_hooks.values()):m.u.hook_del(hook)
    return dict(fast=fast,profiled=instrument,updates=n,seconds=sum(timers.values()),game=h.hexdigest(),
                lcd=display.hexdigest(),stages=timers,hits=hits,disc_page_opens=media.reads-reads)
runs=[]
for fast,prof in ([(True,True)] if args.profile_only else [(False,True)] if 'nano_fast_video' not in m.syms else [(True,False),(False,False),(False,False),(True,False),(True,True)]):
    row=trial(fast,prof);runs.append(row)
    assert all(r['game']==row['game'] and r['lcd']==row['lcd'] for r in runs)
    args.out.write_text(json.dumps(runs,indent=2));print(row,flush=True)
