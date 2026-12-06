"""Replay the physical Pro's 360-update Goodboy route on packaged Nano ARM modules."""
import hashlib, json, struct, sys, time
from pathlib import Path
from PIL import Image
here=Path(__file__).resolve().parent
root=here.parents[2]
sys.path.insert(0,str(here.parent))
from check import Machine
out=root/'build/nano-gpsp'
rom=Path(sys.argv[1]).read_bytes() if sys.argv[1] != "--summarize" else None
def points(f):
    pts=[]
    if f>=780:
        phase=(f-780)%160
        pts.append((15,196) if phase<80 else (71,196))
        jump=phase%80<10
    else:
        if 164<=f<209 or 369<=f<780: pts.append((71,196))
        jump=213<=f<237 or (261<=f<369 and (f-261)%9<3) or (420<=f<780 and (f-420)%60<8)
    if jump: pts.append((407,192))
    if 98<=f<104: pts.append((248,18))
    return pts
def picture(m, stock):
    raw=bytes(m.u.mem_read(m.syms['_ZL6screen' if stock else 'screen'],(256 if stock else 240)*160*2))
    return b''.join(raw[y*512:y*512+480] for y in range(160)) if stock else raw
def run(mode):
    stock=mode=='44vba'
    files={'/Data/Advance/Game.gba':rom}
    if mode=='gpsp-interpreter': files['/Data/Advance/gpsp-interpreter.txt']=b'1'
    m=Machine('advance',files,largest_block=8<<20,artifacts=None if stock else out)
    digest=hashlib.sha256()
    elapsed=changed=0
    snapshots={}
    for f in range(1140):
        t=time.perf_counter()
        m.ticks(1,*points(f))
        dt=time.perf_counter()-t
        if f>=779:
            pic=picture(m,stock)
            if f>=780:
                elapsed+=dt
                digest.update(pic)
                changed+=pic!=last
            last=pic
        if f in (779,859,1139):
            snapshots[f]=hashlib.sha256(pic).hexdigest()
            Image.frombytes('RGB',(240,160),pic,'raw','BGR;16').save(out/f'{mode}-{f}.png')
    compiled=0 if stock else int.from_bytes(m.u.mem_read(m.syms['rom_translation_ptr'],4),'little')-m.syms['rom_translation_cache']
    row=dict(core=mode,seconds=elapsed,updates=360,changed=changed,simulator_updates_per_wall_second=360/elapsed,
             frames_sha256=digest.hexdigest(),audio='same Nano default',checkpoints=snapshots,app_sha256=m.app_sha256,rom_code_bytes_at_end=compiled)
    (out/(mode+'.json')).write_text(json.dumps(row,indent=2)+'\n')
    print(row,flush=True)
    assert changed>50
    return row
def summarize(rows):
    by_name = {row['core']:row for row in rows}
    jit, interp = by_name['gpsp-jit'], by_name['gpsp-interpreter']
    refs = root / 'build/goodboy-ab/verify-gpsp'
    retained = {}
    for frame in (779,859,1139):
        native_hash = jit['checkpoints'].get(str(frame), jit['checkpoints'].get(frame))
        expected = hashlib.sha256((refs/f'frame-{frame}.rgb').read_bytes()).hexdigest()
        retained[frame] = native_hash == expected
    result = dict(runs=rows, pro_reference_matches=retained,
                  interpreter_matches_jit_all_frames=jit['frames_sha256']==interp['frames_sha256'])
    (out/'comparison.json').write_text(json.dumps(result,indent=2)+'\n')
    assert all(retained.values()) and jit['rom_code_bytes_at_end']>0, result

if __name__=='__main__' and sys.argv[1]=='--summarize':
    summarize([json.loads((out/(mode+'.json')).read_text()) for mode in ('gpsp-jit','44vba','gpsp-interpreter')])
elif __name__=='__main__':
    rows=[run(mode) for mode in sys.argv[2:] or ('gpsp-jit','44vba','gpsp-interpreter')]
    if len(rows)==3:
        summarize(rows)
