"""Open a PS1 game in the packaged Arcade, restore a scene and save the GL panel.

With --gl the Data folder gets PS1/gl-triangles.txt, so the core sends
textured primitives through GL ES instead of the software picture.
The simulator runs the GL calls on the host's OpenGL; it does not time them.
"""
import argparse, struct, sys
from pathlib import Path
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import importlib.util
spec = importlib.util.spec_from_file_location("check_arcade", Path(__file__).resolve().parents[1] / "check-arcade.py")
check_arcade = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_arcade)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("data", type=Path, help="Data folder from prepare-library.py")
    p.add_argument("state", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--gl", action="store_true")
    p.add_argument("--ticks", type=int, default=40)
    args = p.parse_args()
    flag = args.data / "PS1" / "gl-triangles.txt"
    if args.gl:
        flag.write_text("on\n")
    elif flag.exists():
        flag.unlink()
    app = check_arcade.Arcade(check_arcade.Disk(args.data))
    app.choose("ps1")
    app.select_game(0)
    mod = app.module
    assert app.u.mem_read(mod["nano_gl_mode"], 1) == (b"\1" if args.gl else b"\0"), "GL mode switch not applied"
    state = args.state.read_bytes()
    state_addr, trampoline = 0x7000000, 0x7800000
    app.u.mem_map(state_addr, (len(state) + 4095) & ~4095)
    app.u.mem_write(state_addr, state)
    app.u.mem_map(trampoline, 4096)
    app.u.mem_write(trampoline, bytes.fromhex("1847"))
    assert app.call(trampoline | 1, state_addr, len(state), 0, mod["retro_unserialize"])
    app.ticks(args.ticks)
    frame = struct.unpack("<11i", app.u.mem_read(mod["nano_gl_frame"], 44))
    rgb, w, h = app.rgb()
    Image.frombytes("RGB", (w, h), rgb).save(args.output)
    print(f"gl={args.gl} triangles={frame[3] // 3} batches={frame[2]} source={frame[4:8]} texture_conversions={frame[9]} upload_bytes={frame[10]} saved {args.output}")


if __name__ == "__main__":
    main()
