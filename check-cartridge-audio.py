"""Select a real cartridge through the library and replay its opening, with PCM and input checks."""
import argparse, array, hashlib, json, struct, time, wave
from pathlib import Path
from PIL import Image, ImageDraw
from check import Machine, ROOT, BASE, SHARED, FB, HEAP

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('system',choices=['Genesis','Advance','Pocket'])
parser.add_argument('slot',type=int)
parser.add_argument('data',type=Path)
parser.add_argument('out',type=Path)
parser.add_argument('--extend',type=int,default=0)
parser.add_argument('--speakers',action='store_true',help='Play generated PCM on the simulator host')
args=parser.parse_args()
folder=args.data/args.system
titles=(folder/'library.txt').read_text().splitlines()
args.out.mkdir(parents=True,exist_ok=True)
rom=(folder/'Games'/f'{args.slot:02d}'/'cart.bin').read_bytes()
files={f'/Data/{args.system}/library.txt':(folder/'library.txt').read_bytes(),f'/Data/{args.system}/Games/{args.slot:02d}/cart.bin':rom}
speaker=None
if args.speakers:
    from audio.simulator import Speaker
    speaker=Speaker()
clip=bytearray(); pairs=0; peak=0; rate=0
def output(raw,hz):
    global pairs,peak,rate
    rate=hz; pairs+=len(raw)//4
    if speaker: speaker.write(raw,hz)
    if not peak or len(clip)<5*hz*4:
        sample_peak=max(map(abs,array.array('h',raw)),default=0)
        peak=max(peak,sample_peak)
        if peak and len(clip)<5*hz*4: clip.extend(raw[:5*hz*4-len(clip)])
name=args.system.lower()
m=Machine(name,files,pcm=output)
assert m.picking() and not m.running()
m.wide=False
if args.slot>=5: m.ticks(1,(200,316));m.ticks(1)
m.ticks(1,(100,53+48*(args.slot%5)))
m.wide=True
assert m.running() and not m.picking()
m.ticks(1)
period=(20000 if m.call(m.syms['genesis_pal']) else 16667) if name=='genesis' else 16743
def step(*points):
    m.ticks(1,*points)
    m.now+=period-16743
def image():
    if name=='advance':
        raw=bytes(m.u.mem_read(m.syms['_ZL6screen'],256*160*2))
        return Image.frombytes('RGB',(256,160),raw,'raw','BGR;16').crop((0,0,240,160))
    if name=='pocket':
        raw=bytes(m.u.mem_read(m.syms['handheld_rgb565'],160*144*2))
        return Image.frombytes('RGB',(160,144),raw,'raw','BGR;16')
    # The LCD buffer is BGRA portrait with the game drawn sideways.
    raw=bytes(m.u.mem_read(FB,240*432*4))
    return Image.frombytes('RGBA',(240,432),raw,'raw','BGRA').transpose(Image.Transpose.ROTATE_90).convert('RGB').crop((80,0,352,140))
def shot(i):
    image().save(args.out/f'{i:04d}.png')
start=(248,18); a=(407, 192); right=(71, 196)
if name=='genesis':
    start=(216, 18); a=(352, 215); right=(80, 189)
title=titles[args.slot]
if name=='genesis':
    number=3 if '3' in title else 2 if '2' in title else 1
    goal={1:1000,2:1700,3:2380}[number]
else: goal=2040 if name=='advance' else 120
for i in range(1,goal+1):
    if name=='genesis':
        tapstart=(number==1 and i in range(620,624)) or (number==2 and i in range(940,944)) or (number==3 and (i in range(610,615) or i in range(820,825)))
        tapa=number==3 and i in range(990,994)
    else:
        tapstart=i<1450 and i%180 in (35,36)
        tapa=i>140 and i%95 in (64,65)
    step(*([start] if tapstart else [a] if tapa else []))
    if i%240==0 or i==goal: shot(i)
    if i%480==0: print(title,i,pairs,peak,flush=True)
for i in range(args.extend):
    # Move past each game's language, slot and vehicle selectors. Release
    # between taps and keep Start away from the actual race to avoid pausing it.
    if name=='advance' and args.slot==0:
        keys=[(64,193)] if i<24 else [right]
    elif name=='advance' and args.slot==2:
        keys=[a] if i%100<70 else [a,(62,197)]
    elif name=='advance' and args.slot==3:
        keys=[start] if i<800 and i%210 in (12,13,14) else [a] if i%85 in (30,31,32) or i>1200 else []
    elif name=='advance' and args.slot==1:
        keys=[start] if i<400 and i%140 in (10,11) else [a] if i%41 in (4,5) else []
    else:
        keys=[a] if i<500 and i%80 in (20,21) or i>=500 else []
    step(*keys)
    if (i+1)%360==0: shot(goal+i+1)
if args.extend: shot(goal+args.extend)
if clip:
    with wave.open(str(args.out/'opening.wav'),'wb') as w:
        w.setparams((2,2,rate,0,'NONE','')); w.writeframes(clip)
ctx=m.u.context_save(); now=m.now
ram=[(a0,bytes(m.u.mem_read(a0,b-a0+1))) for a0,b,_ in m.u.mem_regions() if a0 in (BASE,SHARED,FB,HEAP)]
saved_files=files.copy()
timings=[]
for enabled,held in [(True,False),(True,True),(False,True)]:
    for a0,d in ram: m.u.mem_write(a0,d)
    m.u.context_restore(ctx);m.now=now;files.clear();files.update(saved_files)
    m.u.mem_write(m.syms['nano_sound_on'],bytes([enabled]))
    begin=pairs; prev=image().tobytes(); changes=0; elapsed=0
    for i in range(100):
        t=time.perf_counter()
        step(*([right,a] if held and i%50<25 else [right] if held else []))
        elapsed+=time.perf_counter()-t
        cur=image().tobytes()
        changes+=cur!=prev;prev=cur
    image().save(args.out/('idle.png' if not held else 'move.png'))
    timings.append(dict(enabled=enabled,held=held,simulator_updates_per_mac_second=100/elapsed,changed_images_per_mac_second=changes/elapsed,
        changed=changes,pairs=pairs-begin,end_hash=hashlib.sha256(prev).hexdigest()))
assert timings[1]['end_hash']==timings[2]['end_hash'] and timings[2]['pairs']==0
if name in ('pocket','advance'):
    m.ticks(1);m.ticks(2,(413,120));m.ticks(1)
saves={k:hashlib.sha256(v).hexdigest() for k,v in files.items() if k.endswith('.sav')}
result=dict(title=title,app=m.app_sha256,emulated_period_us=period,opening_frames=goal,extra_play_frames=args.extend,sample_rate=rate,opening_peak=peak,game_changed_with_input=timings[0]['end_hash']!=timings[1]['end_hash'],runs=timings,saves=saves)
if speaker:
    result.update(audio_driver=speaker.driver,queued_stereo_pairs=speaker.frames)
    speaker.close()
(args.out/'result.json').write_text(json.dumps(result,indent=2))
print(json.dumps(result),flush=True)
