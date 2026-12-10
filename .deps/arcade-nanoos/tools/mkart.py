"""Pre-render Arcade's fonts, console silhouettes and icons into src/art.h.
Run with a Python that has Pillow; needs Google Chrome (headless) for the SVG art.
  fonts: Helvetica Neue, 4 bits per pixel, ASCII 32..126 plus \\x01 '·' \\x02 '‹' \\x03 '›' \\x04 '–' \\x05 '…'
  silhouettes (v2 mock): a body mask (A8, tinted at draw time) + the coloured details (ARGB,
  premultiplied), each at the sizes the screens use
  icons: A8 masks drawn in any colour"""
import os, re, subprocess, sys, tempfile
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "src" / "art.h"
FONT = "/System/Library/Fonts/HelveticaNeue.ttc"
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
S = 4   # render scale for the SVG art

FONTS = [  # name, px, face index (0 regular, 1 bold, 10 medium)
    ("F24B", 24, 1), ("F21B", 21, 1), ("F19B", 19, 1), ("F16B", 16, 1), ("F15B", 15, 1),
    ("F13B", 13, 1), ("F13", 13, 0), ("F12", 12, 0), ("F12B", 12, 1), ("F11", 11, 0),
    ("F11B", 11, 1), ("F10", 10, 0), ("F10B", 10, 1), ("F9B", 9, 1), ("F30B", 30, 1), ("F22B", 22, 1),
]
EXTRA = {1: "·", 2: "‹", 3: "›", 4: "–", 5: "…"}

# The console pads: tools/pads.html (copy of arcade-mock/v2/pads.html, the approved flat art), one
# 160x110 SVG per console in this order, then Arcade's own arcade stick. Full colour, drawn on the
# console's card colour; rendered at build time to premultiplied ARGB, cropped to the art.
SIL_KEYS = ["ps", "n64", "snes", "nes", "gba", "gb", "gen", "ms", "gg", "joy"]
SVGS = re.findall(r'<svg viewBox="0 0 160 110">(.*?)</svg>', (HERE / "pads.html").read_text(), re.S)
assert len(SVGS) == len(SIL_KEYS), len(SVGS)
SIL = {k: (160, 110, v) for k, v in zip(SIL_KEYS, SVGS)}
SIL_F = {"card": 0.42, "cover": 0.5, "hero": 0.75, "big": 1.06}   # scale of the 160x110 viewBox
# sizes fitted into a box (w, h) instead of a fixed scale: "thumb" fills a list row's 36 px tile
SIL_FIT = {"thumb": (30, 28), "mini": (22, 21)}   # mini: the All games row tile (27 px)
# nano-gamekit's pause menu (all cores): its own fonts, icons and the pads fitted to its 40 px tile
GK_OUT = HERE.parent.parent / "nano-gamekit" / "gk_art.h"
GK_FONTS = [("GK15B", 15, 1), ("GK13", 13, 0), ("GK13B", 13, 1), ("GK10B", 10, 1), ("GK9B", 9, 1)]
GK_ICONS = ["screen", "tilt", "hash", "info", "gear", "play14"]
GK_FIT = (34, 32)
ICON_PX = 112   # the app icon (tools/icon.png): the arcade stick on black

ICONS = {  # id: (w, h, viewBox, svg) - white on transparent
 "gear": (16, 16, "0 0 24 24", '<g fill="none" stroke="#fff" stroke-width="2.2" stroke-linecap="round"><circle cx="12" cy="12" r="3.4"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1 7 17M17 7l2.1-2.1"/></g>'),
 "back": (10, 14, "0 0 10 16", '<path d="M8 2 2 8l6 6" stroke="#fff" stroke-width="2.4" fill="none" stroke-linecap="round" stroke-linejoin="round"/>'),
 "play": (10, 11, "0 0 10 11", '<path d="M1 0.6 9.6 5.5 1 10.4z" fill="#fff"/>'),
 "play14": (14, 16, "0 0 10 11", '<path d="M1 0.6 9.6 5.5 1 10.4z" fill="#fff"/>'),
 "bolt": (14, 14, "0 0 24 24", '<path d="M13.5 1 4 14h7l-1.5 9L20 10h-7z" fill="#fff"/>'),
 "screen": (14, 14, "0 0 24 24", '<rect x="2.5" y="6" width="19" height="12" rx="2" fill="none" stroke="#fff" stroke-width="2.4"/>'),
 "tilt": (14, 14, "0 0 24 24", '<path d="M19 12a7 7 0 1 1-2.1-5" fill="none" stroke="#fff" stroke-width="2.6" stroke-linecap="round"/><path d="M14 3h6v6z" fill="#fff"/>'),
 "note": (14, 14, "0 0 24 24", '<path d="M9 18V5l11-2v13" fill="none" stroke="#fff" stroke-width="2.4"/><circle cx="6.5" cy="18" r="3.2" fill="#fff"/><circle cx="17.5" cy="16" r="3.2" fill="#fff"/>'),
 "hash": (14, 14, "0 0 24 24", '<path d="M9 3 7 21M17 3l-2 18M3.5 8.5h17M3 15.5h17" stroke="#fff" stroke-width="2.6" stroke-linecap="round"/>'),
 "info": (14, 14, "0 0 24 24", '<circle cx="12" cy="5.5" r="2.2" fill="#fff"/><path d="M12 10v10" stroke="#fff" stroke-width="3" stroke-linecap="round"/>'),
 "rescan": (14, 14, "0 0 24 24", '<path d="M20 12a8 8 0 1 1-2.3-5.7" fill="none" stroke="#fff" stroke-width="2.6" stroke-linecap="round"/><path d="M14.5 2.5h6v6z" fill="#fff"/>'),
 "pad": (14, 14, "0 0 24 24", '<path d="M9 2h6v7h7v6h-7v7H9v-7H2V9h7z" fill="#fff"/>'),
 "heart": (14, 13, "0 0 24 22", '<path d="M12 21 3.5 12.6A5.6 5.6 0 0 1 12 5.2a5.6 5.6 0 0 1 8.5 7.4z" fill="#fff"/>'),
 "heart_o": (14, 13, "0 0 24 22", '<path d="M12 19.2 4.6 11.8A4.4 4.4 0 0 1 12 6.8a4.4 4.4 0 0 1 7.4 5z" fill="none" stroke="#fff" stroke-width="2.4" stroke-linejoin="round"/>'),
 "reset": (14, 14, "0 0 24 24", '<path d="M5 12a7 7 0 1 0 2.1-5" fill="none" stroke="#fff" stroke-width="2.6" stroke-linecap="round"/><path d="M10 3H4v6z" fill="#fff"/>'),
 "menu": (11, 9, "0 0 11 9", '<path d="M0 0h11v1.6H0zM0 3.7h11v1.6H0zM0 7.4h11V9H0z" fill="#fff"/>'),
 "info2": (14, 14, "0 0 24 24", '<circle cx="12" cy="12" r="9" fill="none" stroke="#fff" stroke-width="2.4"/><circle cx="12" cy="7.6" r="1.5" fill="#fff"/><path d="M12 11v6" stroke="#fff" stroke-width="2.4" stroke-linecap="round"/>'),
}


def pack4(im):
    px = list(im.getdata()); d = bytearray((len(px) + 1) // 2)
    for i, p in enumerate(px): d[i >> 1] |= (p * 15 + 127) // 255 << ((i & 1) * 4)
    return d


def carr(name, data, typ="uint8_t"):
    return f"static const {typ} {name}[] = {{" + ",".join(map(str, data)) + "};"


def fonts(out, fonts_list=None, pre="ar"):
    out.append(f"typedef struct {{ uint8_t adv, w; uint16_t pad; uint32_t off; }} {pre}_glyph;")
    out.append(f"typedef struct {{ uint8_t h, asc; const {pre}_glyph *g; const uint8_t *px; }} {pre}_font;")
    for name, size, face in fonts_list or FONTS:
        f = ImageFont.truetype(FONT, size, index=face)
        asc, desc = f.getmetrics(); h = asc + desc
        data = bytearray(); glyphs = []
        for c in range(0, 127):
            ch = EXTRA.get(c) or (chr(c) if c >= 32 else None)
            if ch is None: glyphs.append((0, 0, 0)); continue
            adv = round(f.getlength(ch)); l, t, r, b = f.getbbox(ch)
            w = max(1, max(r, adv) - min(l, 0) + 1)
            im = Image.new("L", (w, h), 0); ImageDraw.Draw(im).text((-min(l, 0), 0), ch, font=f, fill=255)
            glyphs.append((adv, w, len(data))); data += pack4(im)
        out.append(f"static const {pre}_glyph {name}_g[] = {{" + ",".join(f"{{{a},{w},0,{o}}}" for a, w, o in glyphs) + "};")
        out.append(carr(f"{name}_px", data))
        out.append(f"static const {pre}_font {name} = {{{h},{asc},{name}_g,{name}_px}};")


def chrome_shot(html, w, h):
    d = Path(tempfile.mkdtemp(dir=os.environ.get("TMPDIR")))
    (d / "a.html").write_text(html); png = d / "a.png"
    subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=1",
                    "--default-background-color=00000000", f"--window-size={w},{h}", f"--screenshot={png}",
                    f"file://{d}/a.html"], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return Image.open(png).convert("RGBA")


gk_pads = []
gk_icons = {}
def art(out):
    # one page: per pad one cell (full colour), then the icons (white)
    cells = []; x = 0
    CW = 160 * S
    for k in SIL:
        cells.append((k, x)); x += CW
    for k, (w, h, vb, svg) in ICONS.items():
        cells.append(("i:" + k, x)); x += 30 * S
    W = x; H = 110 * S
    html = ["<html><body style='margin:0;background:transparent'>"]
    for k, x0 in cells:
        if k.startswith("i:"):
            w, h, vb, svg = ICONS[k[2:]]
            html.append(f"<svg style='position:absolute;left:{x0}px;top:0' width='{w*S}' height='{h*S}' viewBox='{vb}'>{svg}</svg>")
        else:
            vw, vh, body = SIL[k]
            html.append(f"<svg style='position:absolute;left:{x0}px;top:0' width='{vw*S}' height='{vh*S}' viewBox='0 0 {vw} {vh}'>{body}</svg>")
    html.append("</body></html>")
    page = chrome_shot("".join(html), W, H)
    if os.environ.get("ART_PREVIEW"): page.save(os.environ["ART_PREVIEW"])
    out.append("typedef struct { uint16_t w, h; const uint8_t *a; const uint32_t *rgb; } ar_art;   /* icons: a = A8 mask; pads: rgb = premultiplied ARGB */")
    for k, x0 in cells:
        if k.startswith("i:"):
            name = k[2:]; w, h, vb, svg = ICONS[name]
            a = page.crop((x0, 0, x0 + w * S, h * S)).getchannel("A").resize((w, h), Image.LANCZOS)
            out.append(carr(f"ic_{name}_a", a.getdata()))
            if name in GK_ICONS: gk_icons[name] = (w, h, list(a.getdata()))
            out.append(f"static const ar_art ic_{name} = {{{w},{h},ic_{name}_a,0}};")
            continue
        cell = page.crop((x0, 0, x0 + 160 * S, 110 * S))
        l, t, r, b = cell.getchannel("A").getbbox()
        # crop on whole viewBox units so every size keeps the same edges
        l, t = l // S * S, t // S * S; r, b = -(-r // S) * S, -(-b // S) * S
        art_hi = cell.crop((l, t, r, b)).convert("RGBa")
        def fit(bw, bh):
            f = min(bw / ((r - l) / S), bh / ((b - t) / S)); return f
        sizes = dict(SIL_F); sizes.update({sz: fit(*bx) for sz, bx in SIL_FIT.items()})
        f = fit(*GK_FIT); w = round((r - l) / S * f); h = round((b - t) / S * f)
        px = art_hi.resize((w, h), Image.LANCZOS)
        gk_pads.append((k, w, h, [(al << 24) | (rr << 16) | (g << 8) | bl for (rr, g, bl, al) in px.getdata()]))
        for sz, f in sizes.items():
            w = round((r - l) / S * f); h = round((b - t) / S * f)
            px = art_hi.resize((w, h), Image.LANCZOS)
            rgb = [(al << 24) | (rr << 16) | (g << 8) | bl for (rr, g, bl, al) in px.getdata()]
            nm = f"sil_{k}_{sz}"
            out.append(carr(nm + "_c", rgb, "uint32_t"))
            out.append(f"static const ar_art {nm} = {{{w},{h},0,{nm}_c}};")
        if k == "joy":   # the app icon: the stick centred on black, 112x112
            ic = Image.new("RGBA", (ICON_PX, ICON_PX), (11, 11, 13, 255))
            f = 0.66; w = round((r - l) / S * f); h = round((b - t) / S * f)
            ic.alpha_composite(cell.crop((l, t, r, b)).resize((w, h), Image.LANCZOS), ((ICON_PX - w) // 2, (ICON_PX - h) // 2 + 2))
            ic.convert("RGB").save(HERE / "icon.png")
    for sz in list(SIL_F) + list(SIL_FIT):
        out.append(f"static const ar_art *const sil_{sz}[] = {{" + ",".join(f"&sil_{k}_{sz}" for k in SIL) + "};")
    out.append("enum { " + ", ".join(f"SIL_{k.upper()}" for k in SIL) + " };")


out = ["/* Generated by tools/mkart.py. Do not edit. */", "#pragma once", "#include <stdint.h>"]
fonts(out)
art(out)
OUT.write_text("\n".join(out) + "\n")
print("wrote", OUT, OUT.stat().st_size, "bytes")

g = ["/* Generated by arcade-nanoos/tools/mkart.py. Do not edit.", " * The pause menu's fonts (4 bpp, Helvetica Neue), icons (A8 masks) and console pads", " * (premultiplied ARGB, fitted to its 40 px tile), shared by every core. */",
     "#pragma once", "#include <stdint.h>"]
fonts(g, GK_FONTS, "gka")
g.append("typedef struct { uint16_t w, h; const uint8_t *a; const uint32_t *rgb; } gka_art;")
for name, (w, h, a) in gk_icons.items():
    g.append(carr(f"gka_ic_{name}_a", a)); g.append(f"static const gka_art gka_ic_{name} = {{{w},{h},gka_ic_{name}_a,0}};")
for k, w, h, rgb in gk_pads:
    g.append(carr(f"gka_pad_{k}_c", rgb, "uint32_t")); g.append(f"static const gka_art gka_pad_{k} = {{{w},{h},0,gka_pad_{k}_c}};")
g.append("static const gka_art *const gka_pad[] = {" + ",".join(f"&gka_pad_{k}" for k, *_ in gk_pads) + "};")
g.append("enum { " + ", ".join(f"GKA_{k.upper()}" for k, *_ in gk_pads) + " };")
GK_OUT.write_text("\n".join(g) + "\n")
print("wrote", GK_OUT, GK_OUT.stat().st_size, "bytes")
