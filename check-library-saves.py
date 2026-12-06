"""Select, save, switch games, then relaunch. Files are private to this simulator run."""
import argparse, hashlib, json, sys
from pathlib import Path
from check import Machine
class Media:
    def __init__(self,directory):
        self.root=directory;self.writes={}
    def get(self,name,default):
        if name in self.writes:return self.writes[name]
        if not name.startswith('/Data/'):return default
        p=self.root/name[6:]
        return p.read_bytes() if p.is_file() else default
    def __contains__(self,name):return self.get(name,None) is not None
    def __setitem__(self,name,data):self.writes[name]=data
def select(system,i,media):
    app=Machine(system.lower(),media,**(dict(largest_block=4<<20,heap_blocks=[2<<20,1<<20,512<<10,512<<10]) if system=='PS1' else {}))
    assert app.picking()
    app.wide=False
    if i>=5:app.ticks(1,(209,316));app.ticks(1)
    app.ticks(1,(110,53+48*(i%5)));app.wide=True
    assert app.running() and not app.picking()
    return app
def address(app,system):
    if system=='PS1':return app.call(app.syms['retail_card_data'])+131000
    p=app.sp-256
    return app.call(app.syms['core_battery'],p)+4
p=argparse.ArgumentParser(description=__doc__);p.add_argument('data',type=Path);p.add_argument('output',type=Path)
args=p.parse_args();rows=[]
for sysname in ('PS1','Pocket','Advance'):
    media=Media(args.data)
    expected={}
    for slot in (0,1):
        m=select(sysname,slot,media);addr=address(m,sysname)
        marker=b'NANO'+bytes([slot])+b'SAV'
        assert bytes(m.u.mem_read(addr,len(marker))) not in expected.values()
        m.u.mem_write(addr,marker)
        if sysname=='PS1':
            m.call(m.syms['nano_card_changed']);m.call(m.syms['retail_close_card'])
        else:assert m.call(m.syms['battery_write'])
        expected[slot]=marker
    for slot in (1,0):
        m=select(sysname,slot,media);addr=address(m,sysname)
        assert bytes(m.u.mem_read(addr,len(expected[slot])))==expected[slot]
    saves=[k for k in media.writes if k.endswith('.sav')]
    assert len(set(s.rsplit('-',1)[0] for s in saves))==2
    rows.append(dict(system=sysname,selected=[0,1,1,0],synthetic_save_markers_restored=True,save_paths=saves))
    args.output.write_text(json.dumps(rows,indent=2))
    print(sysname,'passed',flush=True)
