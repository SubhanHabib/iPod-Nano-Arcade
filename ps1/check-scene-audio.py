"""Replay the archived ARM NanoApp scene, switching the libretro PCM sink at runtime."""
import argparse
import array
import hashlib
import json
from pathlib import Path
import runpy
import statistics
import struct
import sys
import time
import wave
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_LR, UC_ARM_REG_PC

arcade = Path(__file__).resolve().parents[1]
project = arcade.parents[1]
sys.path.insert(0, str(arcade))
api = runpy.run_path(str(arcade / 'check-library.py'))
from check import Machine
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('game', choices=['Crash', 'Harry'])
p.add_argument('--out', type=Path, required=True)
p.add_argument('--artifacts', type=Path)
p.add_argument('--warm', action='store_true')
p.add_argument('--stopwatch-only',action='store_true')
p.add_argument('--speakers', action='store_true',help='Queue real-time PCM to the Mac sound device during stopwatch runs')
p.add_argument('--checkpoint', type=Path, required=True)
args = p.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
archive = project / 'build/nano-overnight'
cue = next(Path(x['file']) for x in json.loads((archive / 'inventory.json').read_text()) if x['title'].startswith(args.game))
media = api['DiscImage'](api['DISC']['track_path'](cue))
from zipfile import ZipFile
if args.warm and args.game=='Harry':
    with ZipFile(archive/'release/hogwarts-landscape/checkpoint-2000.zip') as z:
        api['restore_save_files'](media,{k:z.read('saves'+k) for k in json.loads(z.read('state'))['saves']})
pcm=bytearray()
speaker=None
def output(data,rate):
    assert rate==44100
    pcm.extend(data)
    if speaker: speaker.write(data,rate)
m = Machine('ps1', media, largest_block=4<<20, heap_blocks=[2<<20,1<<20,512<<10,512<<10],
            artifacts=args.artifacts,pcm=output)
expected = (project / 'build/nano-ps1-fps' / ('Crash' if args.game == 'Crash' else 'Harry-hall') / 'reference-hashes.txt').read_text().splitlines()
media_hash = hashlib.sha256(media.index).hexdigest()
points = api['LANDSCAPE']['ps1']
ptr = m.call(m.syms['retail_pixels'])
def picture(): return bytes(m.u.mem_read(ptr, 320*240*2))
def restore():
    api['checkpoint'](m,media,media_hash,0,args.checkpoint,restore=True)
    assert hashlib.sha256(picture()).hexdigest() == expected[0]
def control(i):
    names = (['up','cross'] if 28<=i%100<46 else ['up']) if args.game == 'Crash' else ['right']
    return [points[k] for k in names]
def count(name): return int.from_bytes(m.u.mem_read(m.syms[name],4),'little')
if args.warm and not args.checkpoint.exists():
    # During startup we only need the core-visible input, picture and hardware.
    # Run complete frames on the normal app-owned PS1 stack. Restore the app
    # scheduler for the first full SDK callback and verify the scene hash.
    inputs = json.loads((archive/'potter-cold-gameplay/route.json').read_text())['inputs']
    masks=dict(start=128,cross=32,up=1,down=2,left=4,right=8,square=16)
    goal=2650 if args.game=='Crash' else 13000
    m.u.mem_write(m.syms['nano_sound_on'],b'\0')
    for i in range(1,goal+1):
        t=i-1
        if args.game=='Crash': mask=128 if 450<t<=1980 and t%140 in (60,61,62) else 32 if 450<t<=1980 and t%140 in (100,101,102) else 0
        else: mask=sum(masks[k] for a,b,ks in inputs if a<=i<=b for k in ks)
        assert m.call(m.syms['retail_step_on_stack'],mask)
        m.now+=20000
        if i%500==0: print('startup',i,flush=True)
    assert hashlib.sha256(picture()).hexdigest()==expected[0]
    api['checkpoint'](m,media,media_hash,goal,args.checkpoint)

# Use the core's public libretro output setter on the archived build. The
# current build uses the app's sink setter instead. Both receive identical PCM.
sink = 0x7000000
m.u.mem_map(sink,4096)
m.u.mem_write(sink, bytes.fromhex('7047'))
def consume(u, pc, size, data):
    addr,n = u.reg_read(UC_ARM_REG_R0),u.reg_read(UC_ARM_REG_R1)
    output(bytes(u.mem_read(addr,n*4)),44100)
    u.reg_write(UC_ARM_REG_R0,n)
m.u.hook_add(UC_HOOK_CODE,consume,begin=sink,end=sink)
def audio(on):
    if 'nano_platform_pcm' in m.syms:
        m.u.mem_write(m.syms['nano_sound_on'],bytes([on]))
    else:
        m.call(m.syms['retro_set_audio_sample_batch'],(sink|1) if on else m.syms['batch'])
results=[]
expected_run=None
for wall,on in [(False,False),(False,True),(True,True),(True,False),(True,False),(True,True)]:
    if args.stopwatch_only and not wall: continue
    restore()
    pcm.clear()
    audio(on)
    origin=m.now
    start_drawn=count('drawn')
    last=picture()
    changes=updates=callbacks=0
    hashes=[]
    if args.speakers and wall and on:
        from audio.simulator import Speaker
        speaker=Speaker()
    start=time.perf_counter()
    m.uptime_us=(lambda: int(origin+(time.perf_counter()-start)*1e6)) if wall else (lambda: m.now)
    while (time.perf_counter()-start < 30) if wall else (updates<250):
        m.ticks(1,*control(updates+1))
        callbacks+=1
        if not wall: m.now+=3257
        n=count('drawn')-start_drawn
        if n!=updates:
            assert n==updates+1
            updates=n
            cur=picture()
            changes+=cur!=last
            hashes.append(hashlib.sha256(cur).hexdigest())
            last=cur
    duration=time.perf_counter()-start
    m.uptime_us=lambda: m.now
    if not wall:
        if expected_run is None: expected_run=hashes
        else: assert hashes==expected_run
    samples=array.array('h',pcm)
    peak=max(map(abs,samples),default=0)
    assert bool(peak)==on, (args.game,on,len(pcm),peak)
    if not wall and on:
        with wave.open(str(args.out/'scene.wav'),'wb') as wav:
            wav.setparams((2,2,44100,0,'NONE',''))
            wav.writeframes(pcm)
    row=dict(wall=wall,on=on,intervals=updates,changed=changes,seconds=duration,images_per_mac_second=changes/duration,
             intervals_per_mac_second=updates/duration,stereo_pairs=len(pcm)//4,peak=peak,callbacks=callbacks,
             final_picture=hashes[-1],reference_change_decisions_match=[a!=b for a,b in zip([expected[0]]+hashes,hashes)]==[a!=b for a,b in zip(expected,expected[1:len(hashes)+1])] if len(hashes)<=250 else None)
    if speaker:
        row.update(audio_driver=speaker.driver,frames_queued=speaker.frames,empty_queue_observations=speaker.empty_before_batch,
                   overflow_frames=speaker.overflow_frames)
        speaker.close(); speaker=None
    results.append(row)
    (args.out/'runs.json').write_text(json.dumps(dict(app=m.app_sha256,game=args.game,runs=results),indent=2))
    print(row,flush=True)
