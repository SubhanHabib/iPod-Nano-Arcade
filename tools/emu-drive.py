#!/usr/bin/env python3
"""Drive a running NanoEmu (QEMU) over its QMP socket: screenshots, Home, touches.

Usage: tools/emu-drive.py SOCKET OUTPREFIX STEP...
  w:SEC     wait SEC seconds (float)
  s:NAME    screenshot -> OUTPREFIX-NAME.png (.ppm when Pillow is missing)
  k:KEY     press a key for 300 ms (QEMU sendkey names: h = Home, p = Power, spc = Play/Pause,
            left/right = tilt the accelerometer)
  t:X,Y     tap at portrait screen pixel X,Y (240x432). NanoEmu logs it, but NanoOS booted
            without RetailOS does not see touches: use the front end's emu-script.txt instead
  q         quit QEMU
tools/emu-run.sh starts QEMU with the socket and calls this with --steps.
"""
import json, os, socket, sys, time

try:
    from PIL import Image
except ImportError:
    Image = None


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    path, out = sys.argv[1], sys.argv[2]
    s = socket.socket(socket.AF_UNIX)
    for _ in range(200):
        try:
            s.connect(path)
            break
        except OSError:
            time.sleep(0.05)
    else:
        sys.exit(f"emu-drive: no QMP socket at {path}")
    f = s.makefile('rw')
    f.readline()

    def qmp(cmd, args=None):
        f.write(json.dumps({'execute': cmd, 'arguments': args or {}}) + '\n')
        f.flush()
        while True:
            line = f.readline()
            if not line:
                return None   # QEMU went away (quit)
            r = json.loads(line)
            if 'return' in r or 'error' in r:
                if 'error' in r:
                    print('emu-drive: QMP', cmd, r['error'], file=sys.stderr)
                return r

    def touch(x, y, down=None):
        ev = [{'type': 'abs', 'data': {'axis': 'x', 'value': x}},
              {'type': 'abs', 'data': {'axis': 'y', 'value': y}}]
        if down is not None:
            ev.append({'type': 'btn', 'data': {'down': down, 'button': 'left'}})
        qmp('input-send-event', {'events': ev})

    qmp('qmp_capabilities')
    for step in sys.argv[3:]:
        k, _, v = step.partition(':')
        if k == 'w':
            time.sleep(float(v))
        elif k == 's':
            ppm = f'{out}-{v}.ppm'
            qmp('screendump', {'filename': ppm})
            for _ in range(40):   # the file is written by QEMU's main loop
                if os.path.exists(ppm) and os.path.getsize(ppm) >= 240 * 432 * 3:
                    break
                time.sleep(0.05)
            if Image:
                Image.open(ppm).convert('RGB').save(f'{out}-{v}.png')
                os.remove(ppm)
                print(f'{out}-{v}.png')
            else:
                print(ppm)
        elif k == 'k':
            qmp('human-monitor-command', {'command-line': f'sendkey {v} 300'})
            time.sleep(0.4)
        elif k == 't':
            x, y = (int(a) for a in v.split(','))
            X, Y = x * 32767 // 239, y * 32767 // 431
            touch(X, Y, True)
            time.sleep(0.15)
            touch(X, Y, False)
            time.sleep(0.15)
        elif k == 'q':
            qmp('quit')
            return
        else:
            sys.exit(f'emu-drive: bad step {step!r}')


if __name__ == '__main__':
    main()
