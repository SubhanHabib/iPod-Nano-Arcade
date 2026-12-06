"""Generate the portable entry points from the pinned C1 sources and X4 adapter."""

from pathlib import Path
import subprocess
import sys

here = Path(__file__).resolve().parent
root = here.parents[2]
up = root / ".deps/crash-c1/src"
src = root / "build/nano-c1/portable/src"
out = root / "build/nano-c1/src"
out.mkdir(parents=True, exist_ok=True)
subprocess.run(
    [
        sys.executable,
        root / "experiments/crash/native/prepare.py",
        "--output",
        src.parent,
    ],
    check=True,
)
for path in src.glob("*.c"):
    if path.name.startswith("pro_"):
        continue
    body = path.read_text()
    if path.stem == "main":
        body = body.replace("    if (next_lid != (lid_t)-1) crash_end_trial();\n", "")
    if path.stem == "ns":
        a = body.index("  pagemem = (page*)NSFileReadFrom")
        b = body.index("  nss->physical_page_count", a)
        body = body[:a] + body[b:]
        body = body.replace("ps->page = &pagemem[i];", "ps->page = NULL;")
        body = body.replace(
            "    ps->state = 4;\n    NSPageTranslateOffsets",
            "    ps->page = nano_load_page(cur_lid, ps->idx);\n    ps->state = 4;\n    NSPageTranslateOffsets",
        )
        body = body.replace(
            "  free(nss->pagemem);",
            "  for (i=0; i<nss->physical_page_count; i++) { free(nss->physical_pages[i].page); nss->physical_pages[i].page = NULL; }",
        )
        body = body.replace(
            "      tpagemem[idx] = *page;\n      page = &tpagemem[idx];",
            "      /* The corresponding level page stays live through NSKill. */",
        )
        body = '#include "ns.h"\nextern page *nano_load_page(int, int);\n' + body
    if path.stem == "solid":
        body = (up / "solid.c").read_text()
        for axis in "xyz":
            condition = f"if (abs(delta_trans.{axis}) >= abs(max_delta_trans.{axis}))"
            assert condition in body
            # When integer subdivision rounds an axis to zero, its remaining
            # one-unit displacement must still be consumed by the collision loop.
            body = body.replace(
                condition, condition.replace("if (", f"if (max_delta_trans.{axis} && ")
            )
    dest = out / path.name
    if not dest.exists() or body != dest.read_text():
        dest.write_text(body)
tex = (up / "pc/gfx/tex.c").read_text()
(out / "copy.c").write_text(
    '#include "pc/gfx/tex.h"\n'
    + tex[
        tex.index("uint32_t pixel_5551_8888") : tex.index(
            "\n}", tex.index("pixel_5551_8888")
        )
        + 2
    ]
    + "\n"
    + tex[
        tex.index("void TextureCopy(") : tex.index(
            "\n}", tex.index("void TextureCopy(")
        )
        + 2
    ]
)
# Reuse the Pro ordering-table traversal and the fixed-point texture sampler.
board = (root / "experiments/crash/src/native/board.c").read_text()
board = board.replace(
    '#include "esp_flash.h"\n#include "esp_heap_caps.h"', '#include "device_alloc.h"'
)
a, b = board.index("    tpagemem ="), board.index("    context.prims_tail")
board = (
    board[:a]
    + """    image = crash_calloc(512 * 256, 2);
    image_cvt = crash_calloc(512 * 240, 4);
    context.prims_head = crash_malloc(512 * 1024);
"""
    + board[b:]
)
board = board.replace(
    "uint8_t *crash_native_pixels;",
    "uint16_t *crash_native_pixels;\nstatic int has_background;",
)
board = board.replace(
    "heap_caps_calloc(TRIAL_W, TRIAL_H, MALLOC_CAP_SPIRAM)",
    "crash_calloc(TRIAL_W * TRIAL_H, sizeof(uint16_t))",
)
a, b = (
    board.index("    if (crash_native_pixels)\n", board.index("void GLClear")),
    board.index("void *crash_primitive("),
)
board = (
    board[:a]
    + """    has_background = 0;
}
void GLDrawOverlay(int brightness) {
    if (brightness >= 255) {
        memset(crash_native_pixels, 0, TRIAL_W * TRIAL_H * 2);
        has_background = 1;
    }
}
void GLDrawImage(dim2 *dim, uint8_t *data, pnt2 *loc) {
    int left = loc ? (TRIAL_W - dim->w/2)/2 : 0;
    int top = loc ? (TRIAL_H - dim->h/2)/2 : 0;
    if (!data || !crash_native_pixels) return;
    uint32_t *src = (void *)data;
    for (int y=0; y<dim->h/2; ++y) for (int x=0; x<dim->w/2; ++x) {
        if ((unsigned)(x+left)>=TRIAL_W || (unsigned)(y+top)>=TRIAL_H) continue;
        uint32_t c = src[(y*2)*dim->w+x*2];
        crash_native_pixels[(y+top)*TRIAL_W+x+left] = ((c&248)<<8)|((c>>5)&2016)|((c>>19)&31);
    }
    has_background = 1;
}
extern void crash_triangle(uint16_t *, const vec *, const rgba *, const fvec *, int, int, int, int);
"""
    + board[b:]
)
a, b = (
    board.index("        memset(crash_native_pixels, (3 * sky"),
    board.index("        crash_native_polygons = 0;"),
)
board = (
    board[:a]
    + """        if (!has_background) {
            uint16_t c = ((sky_color.r&248)<<8)|((sky_color.g&252)<<3)|(sky_color.b>>3);
            for (int i=0; i<TRIAL_W*TRIAL_H; i++) crash_native_pixels[i]=c;
        }
"""
    + board[b:]
)
board = board.replace("= 34;", "= 40;")  # Two 20 ms PAL fields per game picture.
(out / "scene.c").write_text(board)
raster = (root / "experiments/crash/src/native/raster.c").read_text()
raster = raster.replace("uint8_t *pixels", "uint16_t *pixels").replace(
    "uint8_t *row", "uint16_t *row"
)
raster = raster.replace(
    "int light = (3 * r + 6 * g + blue) / 30;",
    "uint16_t flat = ((r/3 & 248)<<8)|((g/3 & 252)<<3)|(blue/3>>3);",
)
raster = raster.replace(
    "memset(row + start, light, end - start);",
    "for (int x=start; x<end; ++x) row[x]=flat;",
)
a, b = (
    raster.index("            int shade"),
    raster.index("        }", raster.index("            row[x] = shade;")),
)
raster = (
    raster[:a]
    + """            unsigned red = min(31, (r*(texel&31)) / 384);
            unsigned green = min(63, (g*((texel>>5)&31)) / 192);
            unsigned blue5 = min(31, (blue*((texel>>10)&31)) / 384);
            row[x] = (red<<11)|(green<<5)|blue5;
"""
    + raster[b:]
)
# Signed 64-bit division in the inner scanline loop calls a software helper on
# this target. Preserve C1's rounding exactly, including at clipped edges.
recip = [0, 0] + [(1 << 32) // d for d in range(2, 257)]
table = "static const uint32_t nano_reciprocal[] = {" + ",".join(map(str, recip)) + "};\n"
a = raster.index("static int lerp(")
b = raster.index("\n}", a) + 2
raster = raster[:a] + table + '#include "raster-div.h"\n' + raster[b:]
raster = raster.replace("lerp(", "nano_lerp(")
(out / "raster.c").write_text(raster)
