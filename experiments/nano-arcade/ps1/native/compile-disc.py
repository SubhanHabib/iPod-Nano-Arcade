"""Build an optional Nano ARM optimization from a matching, user-supplied PS1 disc."""

import argparse
import fcntl
import shutil
from hashlib import sha256
import json
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
PROFILES = json.loads((HERE / "profiles.json").read_text())
MASK = (1 << 32) - 1


def executable(cue):
    path = runpy.run_path(str(HERE.parent / "prepare-disc.py"))["track_path"](cue)
    with path.open("rb") as disc:

        def sectors(first, size):
            out = bytearray()
            for index in range((size + 2047) // 2048):
                disc.seek((first + index) * 2352 + 24)
                chunk = disc.read(2048)
                if len(chunk) != 2048:
                    raise ValueError("Truncated disc track")
                out.extend(chunk)
            return bytes(out[:size])

        volume = sectors(16, 2048)
        if volume[:7] != b"\x01CD001\x01":
            raise ValueError("Expected an ISO 9660 data track")
        directory = sectors(
            struct.unpack_from("<I", volume, 158)[0],
            struct.unpack_from("<I", volume, 166)[0],
        )
        for offset in range(0, len(directory), 2048):
            pos = offset
            while pos < min(offset + 2048, len(directory)) and directory[pos]:
                rec = directory[pos : pos + directory[pos]]
                if len(rec) < 34:
                    raise ValueError("Invalid disc directory record")
                pos += len(rec)
                name = rec[33 : 33 + rec[32]].split(b";")[0].decode("ascii")
                for title, profile in PROFILES.items():
                    if name != profile["executable"]:
                        continue
                    lba = struct.unpack_from("<I", rec, 2)[0]
                    length = struct.unpack_from("<I", rec, 10)[0]
                    if length > 2 * 1024 * 1024:
                        continue
                    data = sectors(lba, length)
                    if sha256(data).hexdigest() == profile["sha256"]:
                        return title, profile, data[2048:]
    raise ValueError("This disc edition has no matching optimization profile")


# The guest inputs and pending load values are tracked at generation time.
# Each early exit commits only instructions already executed.
def block(pc, words):
    lines = []
    ready = later = None
    length = 0

    def reg(i):
        return f"r->GPR.r[{i}]" if i else "0u"

    def value(i):
        return ready[1] if ready and ready[0] == i else reg(i)

    def finish():
        if not length:
            return "return 0;"
        fields = [str(k) for pair in (ready or (0, 0), later or (0, 0)) for k in pair]
        return (
            f"return finish(r,pc,{length},{words[length - 1]}u,"
            + ",".join(fields)
            + ");"
        )

    for i, w in enumerate(words):
        op = w >> 26
        rs = w >> 21 & 31
        rt = w >> 16 & 31
        rd = w >> 11 & 31
        sa = w >> 6 & 31
        fn = w & 63
        u = w & 65535
        s = u if u < 32768 else u - 65536
        x, y = value(rs), value(rt)
        alu = {
            0: f"{y} << {sa}",
            2: f"{y} >> {sa}",
            3: f"(s32){y} >> {sa}",
            4: f"{y} << ({x}&31)",
            6: f"{y} >> ({x}&31)",
            7: f"(s32){y} >> ({x}&31)",
            33: f"{x}+{y}",
            35: f"{x}-{y}",
            36: f"{x}&{y}",
            37: f"{x}|{y}",
            38: f"{x}^{y}",
            39: f"~({x}|{y})",
            42: f"(s32){x}<(s32){y}",
            43: f"{x}<{y}",
        }
        imm = {
            9: f"{x}+{s & MASK}u",
            10: f"(s32){x}<{s}",
            11: f"{x}<{s & MASK}u",
            12: f"{x}&{u}u",
            13: f"{x}|{u}u",
            14: f"{x}^{u}u",
            15: f"{(u << 16) & MASK}u",
        }
        dest = None
        new = None
        if op == 0 and fn in alu or op in imm:
            dest = rd if op == 0 else rt
            if dest:
                lines.append(f"u32 a{i} = " + (alu[fn] if op == 0 else imm[op]) + ";")
        elif (op == 0 and fn in (32, 34)) or op == 8:
            dest = rd if op == 0 else rt
            sign = "sub" if op == 0 and fn == 34 else "add"
            rhs = y if op == 0 else str(s)
            lines.append(
                f"s32 a{i}; if (__builtin_{sign}_overflow((s32){x},(s32){rhs},&a{i})) {{ {finish()} }}"
            )
        elif op in (32, 33, 35, 36, 37, 40, 41, 43):
            store = op >= 40
            align = 3 if op in (35, 43) else 1 if op in (33, 37, 41) else 0
            typ = {
                32: "s8",
                33: "s16",
                35: "u32",
                36: "u8",
                37: "u16",
                40: "u8",
                41: "u16",
                43: "u32",
            }[op]
            lines.append(
                f"u8 *p{i}; if (!psxm_(&p{i}, r, ({x}+{s & MASK}u)&~{align}u, {int(store)})) {{ {finish()} }}"
            )
            if store:
                # Stores can modify a following instruction in this block.
                lines.append(
                    f"if ((uintptr_t)p{i}-(uintptr_t)text < limit) {{ {finish()} }}"
                )
                lines.append(f"*({typ} *)p{i}={y};")
            else:
                dest = rt
                lines.append(f"u32 a{i}=*({typ} *)p{i};")
                if rt:
                    new = (rt, f"a{i}")
        else:
            break
        if ready:
            lines.append(f"{reg(ready[0])}={ready[1]};")
        if op < 32 and dest:
            lines.append(f"{reg(dest)}=a{i};")
        if later and dest == later[0]:
            later = None
        ready, later = later, new
        length += 1
    if length < 2:
        return None
    lines.append(finish())
    return (
        length,
        f"static unsigned b{pc:x}(psxRegisters *r,const u32 *text,u32 pc) {{ const unsigned limit={length * 4};\n"
        + "\n".join(lines)
        + "\n}",
    )


def compile_game(cue, output):
    for tool in ("arm-none-eabi-gcc", "arm-none-eabi-nm"):
        if not shutil.which(tool):
            raise ValueError(
                f"Missing {tool}. Install the Arm GNU toolchain listed in the README."
            )
    title, profile, image = executable(cue)
    index = output.parent / "disc.idx"
    if (
        not index.is_file()
        or sha256(index.read_bytes()).hexdigest() != profile["index_sha256"]
    ):
        raise ValueError(
            "Choose the prepared folder for this exact disc (disc.idx must match)"
        )
    used = {}
    defs = []
    for start in profile["starts"]:
        pc = start
        end = min(start + 128, profile["base"] + len(image))
        while pc < end:
            off = pc - profile["base"]
            words = struct.unpack_from(f"<{(end - pc) // 4}I", image, off)
            op = words[0] >> 26
            if op in (1, 2, 3, 4, 5, 6, 7) or (op == 0 and words[0] & 63 in (8, 9)):
                break
            candidate = block(pc, words)
            if not candidate:
                pc += 4
                continue
            length, source = candidate
            idx = ((pc >> 2) ^ (pc >> 10)) & 511
            if idx not in used:
                used[idx] = (pc, length)
                defs.extend(
                    (
                        source,
                        f"static const u32 w{pc:x}[]={{"
                        + ",".join(f"{w}u" for w in words[:length])
                        + "};",
                    )
                )
            pc += 4 * length
    table = (
        "static const struct nano_block table[NATIVE_SLOTS]={\n"
        + ",\n".join(
            f"[{idx}]={{{pc}u,{n},w{pc:x},b{pc:x}}}"
            for idx, (pc, n) in sorted(used.items())
        )
        + "};"
    )
    source = (
        (HERE / "block-runtime.h").read_text()
        + "\n"
        + "\n".join(defs)
        + "\n"
        + table
        + "\nconst struct nano_block *entry(void){return table;}\n"
    )
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        c = work / "blocks.c"
        elf = work / "pack.elf"
        blob = work / "native.hbapp"
        c.write_text(source)
        subprocess.run(
            [
                "arm-none-eabi-gcc",
                "-Os",
                "-mthumb",
                "-mcpu=cortex-a5",
                "-mfloat-abi=soft",
                "-mword-relocations",
                "-ffreestanding",
                "-fno-strict-aliasing",
                "-fno-pic",
                "-nostdlib",
                "-I" + str(HERE),
                "-Wl,--build-id=none,-q,-Ttext=0,-e,entry",
                str(c),
                "-o",
                str(elf),
            ],
            check=True,
        )
        runpy.run_path(str(HERE / "pack-elf.py"))["pack"](elf, blob)
        data = blob.read_bytes()
        if sha256(data).hexdigest() != profile["pack_sha256"]:
            raise ValueError(
                "The compiler produced a different pack from the supported build"
            )
        os.replace(blob, output)
    print(f"{title}, {len(used)} ARM blocks, {len(data)} bytes, {output}")
    return title, data


def add_to_library(cue, library):
    """Append any prepared disc and enable an optional pack for an exact match."""
    preparer = runpy.run_path(str(HERE.parent / "prepare-disc.py"))
    expected_index = preparer["disc_index"](cue)
    digest = sha256(expected_index).hexdigest()
    profile = next((p for p in PROFILES.values() if p["index_sha256"] == digest), None)
    def enable_pack(folder):
        if profile:
            try:
                compile_game(cue, folder / "native.hbapp")
            except (ValueError, FileNotFoundError, subprocess.CalledProcessError) as error:
                print(f"Imported disc is playable through the emulator. Optional pack: {error}", file=sys.stderr)
    if library.name != "PS1":
        raise ValueError("Select the Data/PS1 library folder")
    library.mkdir(parents=True, exist_ok=True)
    manifest = library / "library.txt"
    games = library / "Games"
    games.mkdir(exist_ok=True)
    with (library / ".import.lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        labels = manifest.read_bytes().splitlines() if manifest.exists() else []
        if len(labels) > 32 or any(not label for label in labels):
            raise ValueError("Invalid PS1 library.txt")

        def matches(folder):
            index = folder / "disc.idx"
            return index.is_file() and index.read_bytes() == expected_index

        legacy = library / "disc.idx"
        if not labels and legacy.is_file():
            if matches(library):
                enable_pack(library)
                return library
            # A single-disc install reads directly from Data/PS1. Keep that
            # title available when publishing its first multi-game library.
            raw = legacy.read_bytes()
            if len(raw) < 20 or len(raw) % 4:
                raise ValueError("Invalid original PS1 disc index")
            magic, size, chunk = struct.unpack_from("<8sII", raw)
            if (
                magic != b"NANOCD01"
                or chunk != 256 * 2352
                or not size
                or len(raw) != 16 + 4 * ((size + chunk - 1) // chunk)
            ):
                raise ValueError("Invalid original PS1 disc index")
            checks = struct.iter_unpack("<I", raw[16:])
            first = games / "00"
            if first.exists():
                if (
                    not (first / "disc.idx").is_file()
                    or (first / "disc.idx").read_bytes() != raw
                ):
                    raise ValueError("The first library slot belongs to another disc")
            else:
                with tempfile.TemporaryDirectory(dir=games) as temp:
                    staged = Path(temp) / "original"
                    staged.mkdir()
                    for i, (checksum,) in enumerate(checks):
                        name = f"{i:04x}.bin"
                        data = (library / name).read_bytes()
                        if (
                            len(data) != min(chunk, size - i * chunk)
                            or zlib.crc32(data) != checksum
                        ):
                            raise ValueError(f"Original disc page {name} is incomplete")
                        (staged / name).write_bytes(data)
                    (staged / "disc.idx").write_bytes(raw)
                    if (library / "native.hbapp").is_file():
                        shutil.copyfile(
                            library / "native.hbapp", staged / "native.hbapp"
                        )
                    staged.rename(first)
            old_id = sha256(raw).hexdigest()
            old_name = next(
                (p["label"] for p in PROFILES.values() if p["index_sha256"] == old_id),
                "Original PlayStation disc",
            )
            labels = [old_name.encode("ascii")]

        for i in range(len(labels)):
            folder = games / f"{i:02d}"
            if matches(folder):
                enable_pack(folder)
                return folder
        if len(labels) == 32:
            raise ValueError("The PS1 library has 32 games")
        slot = games / f"{len(labels):02d}"
        if slot.exists() and not matches(slot):
            raise ValueError(f"Unlisted folder {slot} belongs to a different disc")
        with tempfile.TemporaryDirectory(dir=library) as temp:
            pending = Path(temp)
            if not slot.exists():
                prepared = pending / "game"
                preparer["prepare"](cue, prepared)
                if not matches(prepared):
                    raise ValueError("Source disc changed during import")
                enable_pack(prepared)
                prepared.rename(slot)
            else:
                # Complete a previous import interrupted before the index rename.
                enable_pack(slot)
            name = profile["label"] if profile else cue.stem
            label = (" ".join(name.split())[:76] or "PlayStation disc").encode("ascii", "replace")
            staged = pending / "library.txt"
            staged.write_bytes(b"\n".join(labels + [label]) + b"\n")
            os.replace(staged, manifest)
        return slot


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cue", type=Path)
    parser.add_argument(
        "folder",
        type=Path,
        help="the Data/PS1 library or an existing numbered game folder",
    )
    parser.add_argument(
        "--library", action="store_true", help="find this disc in Data/PS1 or append it"
    )
    args = parser.parse_args()
    try:
        if args.library:
            print(f"Ready in {add_to_library(args.cue, args.folder)}")
        else:
            compile_game(args.cue, args.folder / "native.hbapp")
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Could not import this optimization: {exc}\n")
