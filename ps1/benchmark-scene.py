"""Replay a saved PS1 scene with the packaged Nano ARM core and count changing game pictures."""

import argparse
import hashlib
import json
import runpy
import sys
import time
from pathlib import Path

arcade = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(arcade))
from check import Machine

library = runpy.run_path(str(arcade / "check-library.py"))


def measure(args):
    if args.arcade_data:
        bundle = runpy.run_path(str(arcade / "check-arcade.py"))
        machine = bundle["Arcade"](
            bundle["Disk"](args.arcade_data),
            largest_block=4 << 20,
            heap_blocks=[4 << 20, 2 << 20, 1 << 20, 512 << 10, 512 << 10],
        )
        machine.choose("ps1")
        machine.select_game(1 if args.route == "hogwarts" else 0)
        symbols = machine.module
    else:
        media = library["DiscImage"](library["DISC"]["track_path"](args.cue))
        machine = Machine(
            "ps1",
            media,
            artifacts=args.artifacts,
            largest_block=4 << 20,
            heap_blocks=[2 << 20, 1 << 20, 512 << 10, 512 << 10],
        )
        machine.ticks(3)
        symbols = machine.syms

    # A portable PCSX state restores guest hardware. The frontend owns the
    # previous scanout separately, which matters for counting the first change.
    state = args.state.read_bytes()
    state_addr, trampoline = 0x7000000, 0x7800000
    machine.u.mem_map(state_addr, (len(state) + 4095) & ~4095)
    machine.u.mem_write(state_addr, state)
    machine.u.mem_map(trampoline, 4096)
    machine.u.mem_write(trampoline, bytes.fromhex("1847"))  # Thumb bx r3 accepts ARM or Thumb functions.
    assert machine.call(trampoline | 1, state_addr, len(state), 0, symbols["retro_unserialize"])
    pixels = machine.call(symbols["retail_pixels"])
    initial = args.picture.read_bytes()
    assert len(initial) == 320 * 240 * 2
    machine.u.mem_write(pixels, initial)
    machine.u.mem_write(symbols["has_picture"], b"\1")
    probe = getattr(args, "graphics_probe", None)
    if probe:
        if not args.arcade_data:
            raise ValueError("A graphics probe needs the packaged Arcade app")
        # Only modify this simulator instance, after boot and state restore.
        # The core still produces its RGB565 output in the no-display probe.
        for name in ("game", "arcade_gl_present"):
            function = machine.syms[name]
            address = function & ~1
            bx_lr = bytes.fromhex("7047" if function & 1 else "1eff2fe1")
            machine.u.mem_write(address, bx_lr)
            machine.u.ctl_remove_cache(address, address + len(bx_lr))
        if probe == "no-display-or-polygons":
            # Preserve transfers, drawing registers, clears, sprites and command
            # consumption. Only PS1 polygon commands lose their drawing handler.
            first = symbols["primTableJ"] + 0x20 * 4
            machine.u.mem_write(first, symbols["primNI"].to_bytes(4, "little") * 32)

    def picture():
        return hashlib.sha256(machine.u.mem_read(pixels, len(initial))).hexdigest()

    def counter(name):
        return int.from_bytes(machine.u.mem_read(symbols[name], 4), "little")

    reference = args.reference.read_text().splitlines()
    previous = picture()
    assert previous == reference[0], "scene start differs from the reference"
    native_start = counter("nano_native_instructions") if "nano_native_table" in symbols else 0
    page_counters = {k: counter(k) for k in ("nano_pages_hits", "nano_pages_fallback", "nano_pages_loads", "nano_bios_misses", "nano_game_misses", "nano_other_ram", "nano_native_delay_slots", "nano_untranslated_delay_slots") if k in symbols}
    if "nano_miss_pc" in symbols:
        machine.u.mem_write(symbols["nano_miss_pc"], bytes(64))
    first_frame = counter("drawn")
    disc_id = bytes(machine.u.mem_read(symbols["CdromId"], 10)).rstrip(b"\0").decode()
    assert disc_id == {"hogwarts": "SLES03665", "beach": "SCES00344"}[args.route]
    controls = library["LANDSCAPE"]["ps1"]
    hashes = []
    changes = callbacks = 0
    origin = machine.now
    start = time.perf_counter()
    if args.seconds:
        machine.uptime_us = lambda: (origin + int((time.perf_counter() - start) * 1e6)) & 0xFFFFFFFF
    while True:
        frame = len(hashes) + 1
        if args.route == "hogwarts":
            keys = ["right"]
        else:
            keys = ["up", "cross"] if 28 <= frame % 100 < 46 else ["up"]
        machine.ticks(1, *(controls[key] for key in keys))
        callbacks += 1
        if not args.seconds:
            # One 20 ms PAL update in the untimed correctness run.
            machine.now += 20000 - 16743
        completed = counter("drawn") - first_frame
        if completed != len(hashes):
            assert completed == frame
            current = picture()
            changes += current != previous
            previous = current
            hashes.append(current)
        if args.seconds:
            now = time.perf_counter()
            deadline = start + (int((now - start) * 60) + 1) / 60
            time.sleep(max(0, deadline - now))
            if time.perf_counter() - start >= args.seconds:
                break
        elif completed == args.updates:
            break
    seconds = time.perf_counter() - start
    assert len(hashes) < len(reference), "provide a longer reference for this test duration"
    matching = sum(current == expected for current, expected in zip(hashes, reference[1:]))
    result = dict(
        route=args.route,
        disc_id=disc_id,
        arm_payload_sha256=machine.app_sha256,
        callbacks=callbacks,
        updates=len(hashes),
        changed_pictures=changes,
        elapsed_seconds=seconds,
        visible_fps=changes / seconds if args.seconds else None,
        reference_matches=matching,
        gameplay_budget_us=counter("slice_budget_us"),
        hashes=hashes,
    )
    if "nano_native_table" in symbols:
        result.update(native_pack_loaded=bool(counter("nano_native_table")),
                      translated_instructions=counter("nano_native_instructions") - native_start)
    if page_counters:
        result["pal_page_counts"] = {k: counter(k) - n for k, n in page_counters.items()}
        result["pal_page_backend"] = bool(counter("nano_pages_active"))
        if "nano_miss_pc" in symbols and "nano_miss_word" in symbols:
            import struct
            result["untranslated_examples"] = list(zip(*[struct.unpack("<16I", machine.u.mem_read(symbols[k],64))
                                                         for k in ("nano_miss_pc","nano_miss_word")]))
    if probe:
        result.update(graphics_probe=probe, visible_fps=None)
    if args.arcade_data:
        if "psx_w" in symbols and "psx_h" in symbols:
            result["ps1_video_mode"] = [counter("psx_w"), counter("psx_h")]
        if "vout_width" in symbols and "vout_height" in symbols:
            result["core_output_size"] = [counter("vout_width"), counter("vout_height")]
        if not probe and "native_stride" in machine.syms and "game_h" in machine.syms:
            result["game_texture_size"] = [machine.word(machine.syms[n]) for n in ("native_stride", "game_h")]
    if args.arcade_data and not probe:
        from PIL import Image

        raw, w, h = machine.rgb()
        panel = Image.frombytes("RGB", (w, h), raw)
        panel.save(args.output.with_suffix(".png"))
        # The central 200x160 pixels never intersect a controller. They map
        # 1:1 to the core image for a 320x240 game centered on this 432x240 panel.
        raw = bytes(machine.u.mem_read(pixels, 320 * 240 * 2))
        display = Image.frombytes("RGB", (320, 240), raw, "raw", "BGR;16")
        from PIL import ImageChops

        difference = ImageChops.difference(panel.crop((116, 40, 316, 200)), display.crop((60, 40, 260, 200)))
        max_error = max(pair[1] for pair in difference.getextrema())
        assert max_error <= 1, ("GL output differs from the PS1 frame", max_error)
        mode = machine.files.get("/Data/PS1/graphics.txt").decode().strip()
        assert mode.startswith("OpenGL ES 1.1"), mode
        result.update(
            panel_max_channel_error=max_error,
            upload=mode,
            host_renderer=machine.panel.renderer,
            gl_calls=dict(machine.panel.calls),
        )
    print(json.dumps({key: value for key, value in result.items() if key not in ("hashes", "gl_calls")}), flush=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("route", choices=("hogwarts", "beach"))
    for name in ("cue", "state", "picture", "reference", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--artifacts", type=Path, help="alternate ps1.zip and ps1/ps1.reloc.elf")
    parser.add_argument(
        "--arcade-data", type=Path, help="use the single GL app and its prepared game library"
    )
    parser.add_argument("--graphics-probe", choices=("no-display", "no-display-or-polygons"),
                        help="simulator-only diagnostic; suppress final display or also skip PS1 polygons")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument(
        "--seconds", type=float, help="time the scene against a real stopwatch at a 60 Hz heartbeat"
    )
    mode.add_argument("--updates", type=int, help="compare this many PAL updates without wall-clock pacing")
    args = parser.parse_args()
    if not (0 < (args.seconds or args.updates or 0)):
        parser.error("the test duration must be positive")
    measure(args)
