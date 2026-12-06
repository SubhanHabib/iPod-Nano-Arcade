"""Count simulated ARM instructions per PS1 update and split them by emulator stage.

Deterministic: the clock does not advance inside a callback, so every update
runs one whole PS1 frame. Instructions are counted per executed translation
block and attributed to the function (and its source object) that contains the
block start. Code outside the app image (a recompiler's cache) is reported as
"recompiled MIPS". This measures ARM instruction count, not device time: cache
misses, memory stalls and the GPU driver are not modelled.
"""
import argparse, bisect, collections, hashlib, json, runpy, subprocess, sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_BLOCK
from unicorn.arm_const import UC_ARM_REG_CPSR

arcade = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(arcade))
from check import Machine, BASE

library = runpy.run_path(str(arcade / "check-library.py"))

STAGES = [  # (object path fragment, stage)
    ("new_dynarec/", "CPU"), ("psxinterpreter", "CPU"), ("psxmem", "CPU"), ("r3000a", "CPU"),
    ("gte", "CPU (GTE)"), ("psxbios", "CPU"), ("native", "CPU"), ("pal-pages", "CPU"),
    ("plugins/dfxvideo", "GPU"), ("plugins/gpu_unai", "GPU"), ("plugins/gpu_neon", "GPU"),
    ("plugins/gpulib", "GPU"), ("libpcsxcore/gpu.o", "GPU"),
    ("plugins/dfsound", "sound"), ("libpcsxcore/spu", "sound"),
    ("cdr", "disc"), ("retail-files", "disc"), ("disc-stream", "disc"), ("decode_xa", "disc"),
    ("psxcounters", "hardware"), ("psxevents", "hardware"), ("psxhw", "hardware"), ("psxdma", "hardware"),
    ("mdec", "hardware"), ("sio", "hardware"), ("pad", "hardware"),
    ("frontend/", "frontend+video"), ("retail-bridge", "frontend+video"), ("cspace", "frontend+video"),
]


def symbol_objects(trees):
    """Map function names to their object path, from build trees or object files."""
    owner = {}
    for tree in trees:
        objects = sorted(tree.rglob("*.o")) if tree.is_dir() else [tree]
        for obj in objects:
            label = str(obj.relative_to(tree)) if tree.is_dir() else obj.name
            out = subprocess.run(["arm-none-eabi-nm", "--defined-only", str(obj)],
                                 capture_output=True, text=True).stdout
            for line in out.splitlines():
                parts = line.split()
                if len(parts) == 3 and parts[1] in "tT":
                    owner.setdefault(parts[2], label)
    return owner


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("route", choices=("hogwarts", "beach"))
    for name in ("cue", "state", "picture", "reference", "output"):
        p.add_argument(name, type=Path)
    p.add_argument("--artifacts", type=Path)
    p.add_argument("--archive", type=Path, action="append", default=[])
    p.add_argument("--updates", type=int, default=30)
    p.add_argument("--warmup", type=int, default=5, help="uncounted updates (recompiler warm-up)")
    p.add_argument("--largest-block", type=int, default=4 << 20)
    p.add_argument("--heap", default="2,1,0.5,0.5", help="heap blocks in MiB")
    p.add_argument("--save-picture", type=Path)
    p.add_argument("--gl", action="store_true", help="GL triangle test mode: capture untextured triangles")
    args = p.parse_args()

    media = library["DiscImage"](library["DISC"]["track_path"](args.cue))
    m = Machine("ps1", media, artifacts=args.artifacts, largest_block=args.largest_block,
                heap_blocks=[int(float(x) * (1 << 20)) for x in args.heap.split(",")])
    m.ticks(3)
    syms = m.syms
    state = args.state.read_bytes()
    state_addr, trampoline = 0x7000000, 0x7800000
    m.u.mem_map(state_addr, (len(state) + 4095) & ~4095)
    m.u.mem_write(state_addr, state)
    m.u.mem_map(trampoline, 4096)
    m.u.mem_write(trampoline, bytes.fromhex("1847"))
    assert m.call(trampoline | 1, state_addr, len(state), 0, syms["retro_unserialize"])
    pixels = m.call(syms["retail_pixels"])
    initial = args.picture.read_bytes()
    m.u.mem_write(pixels, initial)
    m.u.mem_write(syms["has_picture"], b"\1")
    if args.gl:
        m.u.mem_write(syms["nano_gl_mode"], b"\1")
    reference = args.reference.read_text().splitlines()

    build = (args.artifacts / "ps1") if args.artifacts else arcade / "ps1" / "build"
    with (build / "ps1.reloc.elf").open("rb") as f:
        funcs = sorted((BASE + (s["st_value"] & ~1), s["st_size"], s.name)
                       for s in ELFFile(f).get_section_by_name(".symtab").iter_symbols()
                       if s["st_info"]["type"] == "STT_FUNC" and s["st_size"])
    starts = [f[0] for f in funcs]
    owner = symbol_objects(args.archive)

    def stage_of(name):
        obj = owner.get(name, "")
        for fragment, stage in STAGES:
            if fragment in obj:
                return stage
        if name in ("memcpy", "memset", "memmove", "__aeabi_memcpy", "__aeabi_memset", "__aeabi_memclr"):
            return "libc copies"
        return "frontend+video" if obj or name else "other"

    insn_cache = {}

    def count(u, address, size, thumb):
        key = (address, size, thumb)
        n = insn_cache.get(key)
        if n is None:
            if not thumb:
                n = size // 4
            else:
                data, i, n = bytes(u.mem_read(address, size)), 0, 0
                while i < size:
                    hw = data[i] | data[i + 1] << 8
                    i += 4 if (hw >> 11) in (0x1D, 0x1E, 0x1F) else 2
                    n += 1
            insn_cache[key] = n
        return n

    per_func = collections.Counter()
    counting = [False]
    where_cache = {}

    def block(u, address, size, _):
        if not counting[0]:
            return
        thumb = bool(u.reg_read(UC_ARM_REG_CPSR) & 0x20)
        n = count(u, address, size, thumb)
        name = where_cache.get(address)
        if name is None:
            i = bisect.bisect_right(starts, address) - 1
            if i >= 0 and funcs[i][0] <= address < funcs[i][0] + funcs[i][1]:
                name = funcs[i][2]
            elif BASE <= address < BASE + (64 << 20) and address < 0x2000000:
                name = "<app, unnamed>"
            else:
                name = "<outside app: recompiled code or pack>"
            where_cache[address] = name
        per_func[name] += n

    m.u.hook_add(UC_HOOK_BLOCK, block, None)
    controls = library["LANDSCAPE"]["ps1"]
    first_frame = int.from_bytes(m.u.mem_read(syms["drawn"], 4), "little")
    hashes = []
    frame = 0
    while len(hashes) < args.warmup + args.updates:
        frame += 1
        keys = ["right"] if args.route == "hogwarts" else (["up", "cross"] if 28 <= frame % 100 < 46 else ["up"])
        counting[0] = len(hashes) >= args.warmup
        m.ticks(1, *(controls[k] for k in keys))
        m.now += 20000 - 16743
        done = int.from_bytes(m.u.mem_read(syms["drawn"], 4), "little") - first_frame
        if done != len(hashes):
            hashes.append(hashlib.sha256(m.u.mem_read(pixels, 320 * 240 * 2)).hexdigest())
    triangles = None
    if args.gl:
        import struct
        vptr, count, sx, sy, sw, sh, _ = struct.unpack("<7i", m.u.mem_read(syms["nano_gl_frame"], 28))
        raw = bytes(m.u.mem_read(vptr, count * 8)) if count else b""
        triangles = count // 3
        if args.save_picture:
            from PIL import Image, ImageDraw
            img = Image.new("RGB", (sw, sh))
            draw = ImageDraw.Draw(img)
            for t in range(triangles):  # preview: flat average colour per triangle
                v = [struct.unpack_from("<hhBBBB", raw, (3 * t + k) * 8) for k in range(3)]
                fill = tuple(sum(p[c] for p in v) // 3 for c in (2, 3, 4))
                draw.polygon([(p[0] - sx, p[1] - sy) for p in v], fill=fill)
            img.resize((320, 240)).save(args.save_picture)
    elif args.save_picture:
        from PIL import Image
        raw = bytes(m.u.mem_read(pixels, 320 * 240 * 2))
        Image.frombytes("RGB", (320, 240), raw, "raw", "BGR;16").save(args.save_picture)

    stages = collections.Counter()
    for name, n in per_func.items():
        stage = "CPU" if name.startswith("<outside") else stage_of(name)
        stages[stage] += n
    total = sum(stages.values())
    result = dict(
        route=args.route, payload=m.app_sha256, updates=args.updates, warmup=args.warmup,
        arm_instructions_per_update=total / args.updates,
        stages={k: v / args.updates for k, v in stages.most_common()},
        share={k: round(v / total, 4) for k, v in stages.most_common()},
        top_functions=[(k, v / args.updates, stage_of(k)) for k, v in per_func.most_common(40)],
        gl_triangles=triangles,
        reference_matches=sum(a == b for a, b in zip(hashes, reference[1:])),
        hashes=hashes,
    )
    print(json.dumps({k: v for k, v in result.items() if k not in ("hashes", "top_functions")}), flush=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
