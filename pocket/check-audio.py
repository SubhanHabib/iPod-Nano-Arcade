"""Play a known 1 kHz square wave through both cartridge modes, via normal CPU register writes."""
import array, json, sys, wave
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from check import ROOT, Machine
dest=Path(sys.argv[1]);dest.mkdir(exist_ok=True,parents=True)
for kind,ext,source in [('GB','gb','FiveLights.gb'),('GBC','gbc','FiveLightsColor.gbc')]:
    rom=bytearray((ROOT.parents[1]/'examples/five-lights'/source).read_bytes())
    rom[0x100:0x104]=b'\x00\xc3\x50\x01'
    # NR52 power, master volume, left/right CH1, duty, envelope,
    # 11-bit frequency 1917 (131072 / (2048-1917) ~= 1001 Hz), trigger.
    code=bytearray(b'\xf3')
    for reg,value in [(0x26,0x80),(0x24,0x77),(0x25,0x11),(0x11,0x80),(0x12,0xf0),(0x13,0x7d),(0x14,0x87)]:
        code.extend((0x3e,value,0xe0,reg))
    code.extend((0x18,0xfe));rom[0x150:0x150+len(code)]=code
    rom[0x14e:0x150]=b'\0\0';rom[0x14e:0x150]=(sum(rom)%65536).to_bytes(2,'big')
    data=bytearray()
    def consume(raw,rate):
        assert rate==32768
        data.extend(raw)
    m=Machine('pocket',{f'/Data/Pocket/Game.{ext}':bytes(rom)},pcm=consume)
    m.ticks(90)
    samples=array.array('h',data)[::2]
    crossings=sum(a<=0<b for a,b in zip(samples,samples[1:]))
    frequency=crossings*32768/len(samples)
    assert 970<frequency<1030 and max(samples)>0
    with wave.open(str(dest/(kind+'.wav')),'wb') as w:
        w.setparams((2,2,32768,0,'NONE',''));w.writeframes(data)
    before=len(data);m.u.mem_write(m.syms['nano_sound_on'],b'\0');m.ticks(10);assert len(data)==before
    print(json.dumps(dict(mode=kind,hz=frequency,peak=max(samples),stereo_pairs=before//4,muted_samples=0)),flush=True)
