"""Prepare a user-provided big-endian N64 cartridge in a fresh Cart directory."""
import argparse
from pathlib import Path
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("rom", type=Path)
parser.add_argument("cart", type=Path, help="new output directory, for example staging/Data/N64/Cart")
args = parser.parse_args()
size = args.rom.stat().st_size
if not 4096 <= size <= 64 * 1024 * 1024:
    parser.error("expected a 4 KiB to 64 MiB cartridge")
if args.cart.exists():
    parser.error("choose a new output directory")
with args.rom.open("rb") as rom:
    if rom.read(4) != bytes.fromhex("80371240"):
        parser.error("expected a big-endian .z64 cartridge image")
    rom.seek(0)
    args.cart.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.cart.parent) as scratch:
        cart = Path(scratch) / "Cart"
        cart.mkdir()
        for page, offset in enumerate(range(0, size, 32768)):
            expected = min(size - offset, 32768)
            block = rom.read(expected)
            if len(block) != expected:
                parser.error("input changed while reading")
            (cart / f"{page:04x}.bin").write_bytes(block)
        if rom.read(1):
            parser.error("input changed while reading")
        (cart / "size.bin").write_bytes(size.to_bytes(4, "big"))
        cart.rename(args.cart)
