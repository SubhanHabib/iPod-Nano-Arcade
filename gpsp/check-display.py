"""Replay a GBA cartridge through Arcade's interpreter and check its pixels and touch inputs."""
import argparse
import runpy
import sys
from pathlib import Path

frontend = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(frontend))
panel = runpy.run_path(str(frontend / 'ps1/check-panel.py'))
launcher = panel['launcher']


def check_inputs(app):
    width, height = (432, 240) if app.wide else (240, 432)
    start_x = width // 2 + 32
    select_x = width // 2 - 32
    a_x, a_y = width - 25, height - 48
    b_x, b_y = a_x - 41, a_y + 24
    right = (68, height - 44)
    checks = [
        ([(start_x, 61)], 8), ([(start_x, 62)], 0),
        ([(select_x, 59)], 4), ([(select_x + 29, 48)], 4), ([(start_x - 29, 48)], 8),
        ([(a_x, a_y - 60)], 1), ([(b_x - 52, b_y)], 2),
        ([(a_x - 20, a_y + 11)], 1), ([(a_x - 21, a_y + 13)], 2),
        ([right, (a_x, a_y - 52)], 17), ([(width - 1, height - 1)], 1), ([], 0),
    ]
    for points, expected in checks:
        app.ticks(1, *points)
        addr = app.module['io_registers'] + 0x130
        keys = ~int.from_bytes(app.u.mem_read(addr, 2), 'little') & 1023
        assert keys == expected, (width, height, points, keys, expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('data', type=Path, help='prepared Data directory containing Advance/Games')
    parser.add_argument('slot', type=int)
    parser.add_argument('frame', type=int)
    parser.add_argument('output', type=Path)
    parser.add_argument('--sonic', action='store_true', help='use the Sonic title-screen route')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    disk = launcher['Disk'](args.data)
    disk['/Data/Advance/gpsp-interpreter.txt'] = b'1\n'
    app = launcher['Arcade'](disk, largest_block=4 << 20, heap_blocks=[4 << 20, 1 << 20, 512 << 10])
    app.choose('advance')
    app.select_game(args.slot)
    assert not app.word(app.module['dynarec_enable'])
    while (frame := app.word(app.module['gpsp_frames'])) < args.frame:
        points = []
        if args.sonic:
            if frame < 1370 and frame % 110 in (70, 71):
                points = [(248, 55)]
            elif frame < 1370 and frame % 110 in (90, 91):
                points = [(405, 148)]
        elif frame % 107 in (40, 41):
            points = [(405, 148)]
        elif frame % 107 in (81, 82):
            points = [(248, 55)]
        app.ticks(1, *points)
        assert app.word(app.module['gpsp_frames']) == frame + 1
    for orientation in ('landscape', 'portrait'):
        if orientation == 'portrait':
            app.turn()
        address = app.module['screen']
        pixels = app.u.mem_read(address, 240 * 160 * 2)
        panel['check_frame'](app, pixels, app.wide, args.output / (orientation + '.png'), 240, 160, 240)
        check_inputs(app)
    assert disk.get('/Data/Advance/graphics.txt') == b'OpenGL ES 1.1: RGBA tiles\n'
    app.home()
    print('Both orientations passed Start, Select, A, B, Right + A and release at the GBA keypad.', flush=True)


if __name__ == '__main__':
    main()
