#!/usr/bin/env python3
"""Per-function executed-instruction table from an insncount dump.
   report.py DUMP.txt ELF [--top N] [--count SYMBOL]   (--count: symbol whose entry block runs once per unit, e.g. video)"""
import argparse, bisect, subprocess, collections
ap = argparse.ArgumentParser(); ap.add_argument('dump'); ap.add_argument('elf'); ap.add_argument('--top', type=int, default=40)
ap.add_argument('--count', action='append', default=[]); ap.add_argument('--nm', default='arm-none-eabi-nm'); ap.add_argument('--base', type=lambda x: int(x, 0), default=0)
a = ap.parse_args()
syms = []
for l in subprocess.check_output([a.nm, '-n', '--defined-only', a.elf], text=True).split('\n'):
    p = l.split()
    if len(p) == 3 and p[1] in 'tTwWiI': syms.append((int(p[0], 16), p[2]))
addr = [s[0] for s in syms]
tot = collections.Counter(); calls = collections.Counter(); total = 0; entries = {}
for l in open(a.dump):
    v, n, c = l.split(); v = int(v, 16) + a.base; n = int(n); c = int(c)
    i = bisect.bisect_right(addr, v) - 1
    name = syms[i][1] if i >= 0 and v - syms[i][0] < 0x20000 else '?'
    tot[name] += n * c; total += n * c
    if i >= 0 and syms[i][0] == v: entries[name] = entries.get(name, 0) + c
print(f'total {total} instructions')
for s in a.count: print(f'  {s}: {entries.get(s, 0)} runs of its entry block  -> {total / max(1, entries.get(s, 0)):.0f} instructions each')
for name, n in tot.most_common(a.top):
    print(f'{n:14d} {100 * n / total:5.1f}%  {name}' + (f'  (entry x{entries[name]})' if name in entries else ''))
