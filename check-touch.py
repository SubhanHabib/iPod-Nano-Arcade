"""Check button artwork, hit areas and two-finger input in the packaged Nano apps."""

import argparse
import itertools
import json
import runpy
import struct
from pathlib import Path

from elftools.elf.elffile import ELFFile

from check import BASE, FB, Machine, ROOT


def touchscreen_input(machine, archive):
    if machine.core == 'genesis':
        return machine.syms['nano_input']
    directory = archive / machine.core if archive else ROOT / machine.core / 'build'
    # PS1 also links a libretro callback called input. Find the LCD handler by source file.
    with (directory / (machine.core + '.reloc.elf')).open('rb') as source:
        filename = None
        for symbol in ELFFile(source).get_section_by_name('.symtab').iter_symbols():
            if symbol['st_info']['type'] == 'STT_FILE':
                filename = symbol.name
            if symbol.name == 'input' and filename == 'screen.c':
                return BASE + symbol['st_value']
    raise ValueError('Missing touchscreen input symbol')


def controls(machine):
    def point(symbol, index=0):
        return struct.unpack('<ii', machine.u.mem_read(machine.syms[symbol] + 8 * index, 8))

    if machine.core == 'genesis':
        radius = 19 if machine.wide else 20
        return [
            (0, *point('pad'), 45, 45),
            (128, *point('start'), 24, 9),
            (1024, *point('rotate'), 11, 11),
            *((key, *point('face', i), radius, radius) for i, key in enumerate((64, 16, 32))),
        ]

    count = int.from_bytes(machine.u.mem_read(machine.syms['button_count'], 4), 'little')
    buttons = [(0, *point('pad'), 38, 38)]
    for i in range(count):
        data = machine.u.mem_read(machine.syms['buttons'] + 24 * i, 24)
        buttons.append(struct.unpack('<IiiiiI', data)[:5])
    return buttons


def decode(machine, function, *points):
    native = [machine.pos(x, y) for x, y in points]
    if machine.core == 'genesis':
        touches = machine.sp - 384
        turn = touches + 128
        machine.u.mem_write(touches, b''.join(struct.pack('<ii', *xy) for xy in native))
        keys = machine.call(function, touches, len(native), turn)
        return keys | (1024 if machine.u.mem_read(turn, 1)[0] else 0)
    if len(points) == 1:
        return machine.call(function, *native[0])

    machine.u.mem_write(machine.syms['pending'], bytes(4))
    machine.u.mem_write(machine.syms['next_frame'], (machine.now + 1000000).to_bytes(4, 'little'))
    machine.ticks(1, *points)
    return int.from_bytes(machine.u.mem_read(machine.syms['pending'], 4), 'little')


def check_between_face_buttons(machine, function, buttons):
    # Test both sides of the midpoint for adjacent round face buttons. Points in the
    # gap must map to their nearest centre even though both expanded targets cover them.
    faces = [b for b in buttons if b[0] not in (0,1024) and b[3] == b[4]]
    passed = set()
    for left, right in itertools.combinations(faces, 2):
        for fraction in (0.45, 0.48, 0.52, 0.55):
            x = round(left[1] + fraction * (right[1] - left[1]))
            y = round(left[2] + fraction * (right[2] - left[2]))
            distances = sorted(((x-b[1])**2 + (y-b[2])**2, b) for b in faces)
            a, b = distances[:2]
            if {a[1][0], b[1][0]} != {left[0], right[0]} or a[0] == b[0]:
                continue
            if not all(button[3]**2 < dist <= (button[3]+20)**2 for dist, button in (a, b)):
                continue
            assert decode(machine, function, (x,y)) == a[1][0], (machine.core, machine.wide, x, y)
            passed.add((x,y))
    assert passed, (machine.core, machine.wide, 'no shared-gap probes')
    return len(passed)


def check_layout(core, wide, cue, api):
    media = api['DiscImage'](api['DISC']['track_path'](cue)) if core == 'ps1' else {}
    machine = Machine(core, media)
    machine.ticks(1)
    if not wide:
        machine.turn()
    buttons = controls(machine)
    current = touchscreen_input(machine, None)
    width, height = (432,240) if wide else (240,432)
    lookup = {b[0]: b[1:] for b in buttons}
    system = [128] if core == 'genesis' else [64,128]
    assert lookup[128][:2] == (width//2 + (32 if len(system)==2 else 0),18)
    if 64 in system:
        assert lookup[64][:2] == (width//2-32,18)
    rotate = lookup[1024]
    assert rotate[0] == (20 if wide else width//2) and rotate[2:] == (11,11)
    assert rotate[1] == (120 if wide else (height + (180 if core in ('genesis','ps1') else (216 if core=='pocket' else 160)))//2)
    px,py,pr,_ = lookup[0]
    assert px-pr == height-1-py-pr == 5
    faces = [b for b in buttons if b[0] not in (0,1024) and b[3]==b[4]]
    assert max(b[1]+b[3] for b in faces)==width-6 and max(b[2]+b[4] for b in faces)==height-6
    for key, x, y, rx, ry in buttons:
        if key:
            assert decode(machine,current,(x,y)) == key, (core,wide,key)
    for key in system:
        x,y,rx,ry = lookup[key]
        assert ry==9
        target_rows = 62 if core in ("genesis", "advance", "pocket") else 37
        for yy in range(target_rows):
            assert decode(machine,current,(x,yy)) == key, (core,wide,key,yy)
        assert decode(machine,current,(x,target_rows)) != key
        for dx in (-min(rx+6,31),min(rx+6,31)):
            assert decode(machine,current,(x+dx,y)) == key, (core,wide,key,dx)
    x,y,_,_ = lookup[1024]
    assert decode(machine,current,(x+21,y)) == 1024
    assert decode(machine,current,(x,y-21)) == 1024, (core,wide,x,y,decode(machine,current,(x,y-21)))
    splits = check_between_face_buttons(machine,current,buttons)
    if core == 'genesis':
        # Free space to the left of each slanted face button, outside its artwork.
        for key in (64,16,32):
            x,y,rx,ry=lookup[key]
            offset = (-rx-24,0) if key==64 else (-rx-12,-ry-12)
            assert decode(machine,current,(x+offset[0],y+offset[1])) == key
    elif core in ('advance', 'pocket'):
        ax,ay,_,_=lookup[32]
        bx,by,_,_=lookup[16]
        # In Pocket portrait the Save icon itself is 60 pixels above A.
        assert decode(machine,current,(ax,ay-45)) == 32
        if 2048 in lookup:
            assert decode(machine,current,lookup[2048][:2]) == 2048
        assert decode(machine,current,(bx-52,by)) == 16
    action = 64 if core == 'genesis' else 32
    px,py,_,_ = lookup[0]
    ax,ay,_,_ = lookup[action]
    assert decode(machine,current,(px+24,py-18),(ax,ay)) == 1|8|action
    if len(system)==2:
        assert decode(machine,current,lookup[64][:2],lookup[128][:2]) == 64|128
    return dict(app=core, landscape=wide, button_height=19, target_height=target_rows,
                shared_gap_probes=splits, diagonal_plus_action=True, buttons=len(buttons)-1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cue', type=Path)
    parser.add_argument('results', type=Path)
    args = parser.parse_args()
    api = runpy.run_path(str(ROOT / 'check-library.py'))
    results = [check_layout(core, wide, args.cue, api)
               for core in ('genesis','pocket','advance','ps1') for wide in (True,False)]
    args.results.write_text(json.dumps(results, indent=2) + '\n')
    for layout in results:
        print(layout)
