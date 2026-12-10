"""Arcade home icon: the arcade stick on a glossy disc, in the shape (alpha mask, gloss line,
drop shadow) of the other NanoOS home-screen icons. icon.bin = 32-byte header + 112x112 BGRA,
straight alpha. Usage: mkicon.py template_icon.bin current_arcade_icon.bin out.bin"""
import sys
from PIL import Image
def load(p):
    d = open(p, 'rb').read()
    return d[:32], Image.frombytes('RGBA', (112, 112), d[32:], 'raw', 'BGRA')
hdr, T = load(sys.argv[1]); _, C = load(sys.argv[2])
t = T.load()
def white(p): return p[0] > 225 and p[1] > 225 and p[2] > 225
def lum(p): return 0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2]
# per column: the gloss line (first row where the disc turns dark), glyph columns interpolated
line = {}
for x in range(112):
    col = [(y, t[x, y]) for y in range(112) if t[x, y][3] == 255 and not white(t[x, y]) and t[x, y][:3] != (0, 0, 0)]
    if len(col) < 4: continue
    for (y0, a), (y1, b) in zip(col, col[1:]):
        if lum(a) - lum(b) > 25 and y1 - y0 <= 2: line[x] = y1; break
import numpy as np
xs = [x for x in sorted(line) if x < 30 or x > 86]   # clear of the template's glyph
fit = np.polyfit(xs, [line[x] for x in xs], 2)
def gl(x): return float(np.polyval(fit, x))
# template reference colours (light top, dark bottom) and the new ones
REF_TOP, REF_BOT = lum((175, 139, 190)), lum((105, 50, 129))
TOP, BOT = (92, 96, 112), (44, 46, 56)     # slate: the Arcade icon stays dark, now glossy and round
out = Image.new('RGBA', (112, 112)); o = out.load()
for y in range(112):
    for x in range(112):
        p = t[x, y]
        if p[3] == 0: o[x, y] = (0, 0, 0, 0); continue
        if p[:3] == (0, 0, 0): o[x, y] = p; continue          # drop shadow
        top = y < gl(x)
        ref, base = (REF_TOP, TOP) if top else (REF_BOT, BOT)
        k = 1.06 - 0.12 * y / 111   # soft top-to-bottom shading (the template glyph is not copied)
        o[x, y] = tuple(max(0, min(255, round(c * k))) for c in base) + (p[3],)
# the stick art from the old icon: keyed off its black background, scaled into the disc
bg = (11, 11, 13)
c = C.load(); art = Image.new('RGBA', (112, 112)); a = art.load()
for y in range(112):
    for x in range(112):
        r, g, b, _ = c[x, y]; d = abs(r - bg[0]) + abs(g - bg[1]) + abs(b - bg[2])
        a[x, y] = (r, g, b, 0 if d < 6 else 255 if d > 24 else round((d - 6) * 255 / 18))
art = art.crop(art.getbbox())
W = 70; H = round(art.height * W / art.width)
art = art.resize((W, H), Image.LANCZOS)
cy = 53   # disc centre row (template: top edge 6, gloss line ~48)
out.alpha_composite(art, ((112 - W) // 2, cy - H // 2 + 2))
# the art only lands on opaque disc pixels, so the mask stays the template's
open(sys.argv[3], 'wb').write(hdr + out.tobytes('raw', 'BGRA'))
print('gloss line', [round(gl(x)) for x in (10, 56, 100)], 'art', W, H)
