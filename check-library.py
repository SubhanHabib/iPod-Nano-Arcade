"""Replay cartridge or disc input routes on the packaged Nano ARM app and save screen evidence."""
import argparse
import json
import re
import runpy
import struct
import time
import zlib
from hashlib import sha256
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from unicorn import arm_const

from PIL import Image, ImageChops
from check import BASE, FB, HEAP, SHARED, Machine

ROOT = Path(__file__).resolve().parent
DISC = runpy.run_path(str(ROOT / 'ps1/prepare-disc.py'))
LANDSCAPE = {
    'genesis': {'start': (216, 18), 'right': (80, 189), 'left': (20, 189), 'up': (50, 158),
                'down': (50, 220), 'a': (352, 215), 'b': (380, 184), 'c': (407, 153)},
    'ps1': {'start': (248, 18), 'select': (184, 18), 'right': (71, 196), 'left': (15, 196),
            'up': (43, 168), 'down': (43, 224), 'cross': (378, 216), 'square': (348, 186),
            'triangle': (378, 156), 'circle': (408, 186), 'l1': (26, 54), 'r1': (406, 54),
            'l2': (26, 20), 'r2': (406, 20)},
}
PORTRAIT = {
    'genesis': {'start': (120, 18), 'right': (80, 381), 'left': (20, 381), 'up': (50, 350),
                'down': (50, 412), 'a': (153, 406), 'b': (184, 375), 'c': (214, 344)},
    'ps1': {'start': (152, 18), 'select': (88, 18), 'right': (71, 388), 'left': (15, 388),
            'up': (43, 360), 'down': (43, 416), 'cross': (186, 408), 'square': (156, 378),
            'triangle': (186, 348), 'circle': (216, 378), 'l1': (74, 200), 'r1': (166, 200),
            'l2': (26, 200), 'r2': (214, 200)},
}


class DiscImage:
    """Expose the preparer's identical numbered pages without a second full disc copy."""
    def __init__(self, track):
        self.file = track.open('rb')
        self.chunk = DISC['CHUNK']
        self.size = track.stat().st_size
        self.diagnostics = {}
        self.saves = {}
        self.reads = 0
        self.file.seek(16 * DISC['SECTOR'] + 24)
        if self.file.read(7) != b'\x01CD001\x01' or self.size % DISC['SECTOR']:
            raise ValueError(f'Invalid raw track: {track}')
        self.file.seek(0)
        checks = [zlib.crc32(page) for page in iter(lambda: self.file.read(self.chunk), b'')]
        if not 1 <= len(checks) <= 2048:
            raise ValueError(f'Unsupported disc size: {self.size}')
        self.index = struct.pack('<8sII', b'NANOCD01', self.size, self.chunk) + struct.pack(f'<{len(checks)}I', *checks)

    def __contains__(self, key):
        return key == '/Data/PS1/disc.idx' or key in self.saves

    def __setitem__(self, key, data):
        if key.startswith('/Data/NanoArcade/') and key.endswith('.sav'):
            self.saves[key] = data
            return
        self.diagnostics[key] = data.decode()

    def get(self, key, default):
        if key in self.saves:
            return self.saves[key]
        if key == '/Data/PS1/disc.idx':
            return self.index
        m = re.fullmatch(r'/Data/PS1/([a-f0-9]{4})\.bin', key)
        if not m:
            return default
        self.file.seek(int(m[1], 16) * self.chunk)
        self.reads += 1
        return self.file.read(self.chunk)

def snapshot_regions(m):
    return [(a, b-a+1) for a,b,_ in m.u.mem_regions() if a in (BASE, SHARED, FB, HEAP)]


def save_files(media):
    files = media.saves if isinstance(media, DiscImage) else media
    return {name: data for name, data in files.items() if name.endswith('.sav')}


def restore_save_files(media, saved):
    files = media.saves if isinstance(media, DiscImage) else media
    for name in save_files(media).keys() - saved.keys():
        del files[name]
    files.update(saved)


def checkpoint(m, media, identity, frame, path, *, restore=False):
    # The raw-surface callback has returned. The cores use integer ARM registers and soft float.
    regs = [getattr(arm_const, f'UC_ARM_REG_R{i}') for i in range(13)]
    regs += [arm_const.UC_ARM_REG_SP, arm_const.UC_ARM_REG_LR, arm_const.UC_ARM_REG_PC]
    cpsr = arm_const.UC_ARM_REG_CPSR
    regions = snapshot_regions(m)
    if restore:
        with ZipFile(path) as z:
            state = json.loads(z.read('state'))
            if (state['build'],state['media'],state['wide'],state['regions']) != (m.app_sha256,identity,m.wide,[list(x) for x in regions]):
                raise ValueError('Checkpoint requires the same app, game, layout and heap map')
            for addr,size in regions:
                data = z.read(str(addr))
                assert len(data) == size
                m.u.mem_write(addr,data)
            m.u.reg_write(cpsr,state['cpsr'])
            for reg,value in zip(regs,state['regs'],strict=True):
                m.u.reg_write(reg,value)
            m.now = state['now']
            m.free_blocks = [tuple(x) for x in state['free']]
            m.allocations = dict(state['allocations'])
            restore_save_files(media, {name: z.read('saves'+name) for name in state['saves']})
            return state['frame']
    saves = save_files(media)
    state = dict(build=m.app_sha256,media=identity,wide=m.wide,frame=frame,regions=regions,
                 now=m.now,free=m.free_blocks,allocations=list(m.allocations.items()),regs=[m.u.reg_read(r) for r in regs],
                 cpsr=m.u.reg_read(cpsr),saves=list(saves))
    tmp = path.with_suffix('.tmp')
    with ZipFile(tmp,'w',ZIP_DEFLATED,compresslevel=1) as z:
        for addr,size in regions: z.writestr(str(addr), bytes(m.u.mem_read(addr,size)))
        for name,data in saves.items(): z.writestr('saves'+name,data)
        z.writestr('state',json.dumps(state))
    tmp.replace(path)


def branch_inputs(m, core, period, points, variants, output):
    """Try each input sequence from identical machine and allocator state."""
    ctx = m.u.context_save()
    buffers = [(a, bytes(m.u.mem_read(a, b - a + 1))) for a, b, _ in m.u.mem_regions()
               if a in (BASE, SHARED, FB, HEAP)]
    free, allocated, now = list(m.free_blocks), dict(m.allocations), m.now
    saves = save_files(m.files)
    for name, sequences in variants.items():
        restore_save_files(m.files, saves)
        m.u.context_restore(ctx)
        for addr, data in buffers:
            m.u.mem_write(addr, data)
        m.free_blocks, m.allocations, m.now = list(free), dict(allocated), now
        for count, buttons in sequences:
            for _ in range(count):
                m.ticks(1, *(points[key] for key in buttons))
                m.now += period - 16743
        if core == 'ps1':
            raw = m.u.mem_read(m.call(m.syms['retail_pixels']), 320*240*2)
            img = Image.frombytes('RGB', (320, 240), bytes(raw), 'raw', 'BGR;16')
        else:
            raw, w, h = m.rgb()
            # Exclude every touch highlight and both gutters from the comparison.
            img = Image.frombytes('RGB', (w,h), raw).crop((106,0,326,240) if m.wide else (0,0,240,180))
        img.save(output / f'branch-{name}.png')
    idle = Image.open(output / 'branch-idle.png').convert('RGB')
    return {name: sum(1 for px in ImageChops.difference(idle, Image.open(output / f'branch-{name}.png')).get_flattened_data()
                      if px != (0,0,0)) for name in variants if name != 'idle'}


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('game', type=Path)
    cli.add_argument('route', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('--layout', choices=['portrait', 'landscape'], default='landscape')
    restart = cli.add_mutually_exclusive_group()
    restart.add_argument('--resume', type=Path)
    restart.add_argument('--cold-boot-saves', type=Path, metavar='CHECKPOINT',
                         help='Start the game from power-on using only its saved disk files.')
    args = cli.parse_args()
    route = json.loads(args.route.read_text())
    args.output.mkdir(parents=True, exist_ok=True)
    if args.game.suffix.lower() == '.cue':
        core = 'ps1'
        media = DiscImage(DISC['track_path'](args.game))
    else:
        core = 'genesis'
        media = {'/Data/Genesis/Game.md': args.game.read_bytes()}
    identity = sha256(media.index if core == 'ps1' else media['/Data/Genesis/Game.md']).hexdigest()
    if args.cold_boot_saves:
        with ZipFile(args.cold_boot_saves) as z:
            state = json.loads(z.read('state'))
            if state['media'] != identity or not state['saves']:
                raise ValueError('The checkpoint must contain saves for this game')
            restore_save_files(media, {name: z.read('saves'+name) for name in state['saves']})
    started = time.monotonic()
    m = Machine(core, media, largest_block=4 << 20, heap_blocks=[2 << 20, 1 << 20, 512 << 10, 512 << 10])
    if core == 'ps1':
        assert m.u.mem_read(m.syms['ps1_demo'], 1) == b'\0'
    else:
        ptr = struct.unpack('<I', m.u.mem_read(m.syms['ROM_DATA'], 4))[0]
        assert ptr in m.allocations, 'Built-in demo selected instead of cartridge'
    period = m.call(m.syms['retail_period']) if core == 'ps1' else (20000 if m.call(m.syms['genesis_pal']) else 16667)
    if args.layout == 'portrait':
        m.turn()
    points = (LANDSCAPE if m.wide else PORTRAIT)[core]
    assert all(key in points for _, _, keys in route['inputs'] for key in keys)
    report = dict(game=args.game.stem, system=core, layout=args.layout, period_us=period,
                  build_sha256=m.app_sha256, inputs=route['inputs'], frames=0, observed_screens={})
    if args.cold_boot_saves:
        report['cold_boot_saves_from'] = str(args.cold_boot_saves)
    def save_report():
        target = args.output / 'result.json'
        tmp = target.with_suffix('.tmp')
        tmp.write_text(json.dumps(report, indent=2) + '\n')
        tmp.replace(target)
    save_report()
    start = checkpoint(m, media, identity, 0, args.resume, restore=True) if args.resume else 0
    if args.resume: report['resumed_at_update'] = start
    for f in range(start + 1, route['frames'] + 1):
        keys = [key for first, last, buttons in route['inputs'] if first <= f <= last for key in buttons]
        assert len(keys) <= 2, 'Harness models two simultaneous fingers'
        m.ticks(1, *(points[key] for key in keys))
        m.now += period - 16743
        if f in route.get('checkpoints', []):
            checkpoint(m, media, identity, f, args.output / f'checkpoint-{f}.zip')
        if f in route.get('captures', []) or f % route.get('interval', 200) == 0 or f == route['frames']:
            rgb, w, h = m.rgb()
            Image.frombytes('RGB', (w,h), rgb).save(args.output / f'{f:05d}.png')
            report['observed_screens'][f] = sha256(rgb).hexdigest()[:16]
            report['frames'] = f
            report['save_files'] = {name: sha256(data).hexdigest() for name, data in save_files(media).items()}
            if core == 'genesis':
                # Raw bytes for comparing states across input branches, outside the controls.
                report['work_ram_hash'] = sha256(m.u.mem_read(m.syms['M68K_RAM'], 65536)).hexdigest()
            else:
                report['page_opens'] = media.reads
                report['game_buffer_hash'] = sha256(m.u.mem_read(m.call(m.syms['retail_pixels']), 320*240*2)).hexdigest()
            save_report()
            print(f'{args.game.stem}: {f}/{route["frames"]} updates, {time.monotonic()-started:.1f} host seconds', flush=True)
    if 'branches' in route:
        lengths = {sum(count for count, _ in moves) for moves in route['branches'].values()}
        if len(lengths) != 1 or 'idle' not in route['branches']:
            raise ValueError('Branches must include idle and run for the same number of updates')
        report['changed_game_pixels_vs_idle'] = branch_inputs(m, core, period, points, route['branches'], args.output)
        save_report()
        print('Changed game pixels against idle:', report['changed_game_pixels_vs_idle'], flush=True)


if __name__ == '__main__':
    main()
