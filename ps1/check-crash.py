"""Run one retail entry point on the PS1 Lab ARM core. Bypass disc/BIOS boot in this diagnostic."""

from pathlib import Path
import struct
import sys
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R1

root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root / ".deps/mgs-native/port"))
from extract_disc import Disc

sys.path.insert(0, str(root / "experiments/nano-arcade"))
from check import Machine

path = Path(sys.argv[1])
disc = Disc(path)
try:
    pvd = disc.sector(16)
    entries = {
        name: (lba, size)
        for name, lba, size, _ in disc.listdir(
            struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0]
        )
    }
    lba, size = entries["SCES_003.44"]
    assert 0 < size <= 2 << 20 and lba + (size + 2047) // 2048 <= path.stat().st_size // 2352
    exe = disc.read(lba, size)
finally:
    disc.fh.close()
assert exe[:8] == b"PS-X EXE"
entry, gp, addr, size = struct.unpack_from("<4I", exe, 0x10)
sp, offset = struct.unpack_from("<2I", exe, 0x30)
m = Machine("ps1", {})
u = m.u
cpu = m.syms["cpu"]
word = lambda a: struct.unpack("<I", u.mem_read(a, 4))[0]


def setw(a, v):
    u.mem_write(a, struct.pack("<I", v))


ram = word(m.syms["ram"])
phys = addr & 0x1FFFFFFF
assert (
    phys + size <= 2 << 20
    and size <= len(exe) - 2048
    and (entry & 0x1FFFFFFF) in range(phys, phys + size)
)
u.mem_write(ram, bytes(2 << 20))
u.mem_write(ram + phys, bytes(exe[2048 : 2048 + size]))
m.call(m.syms["psx_cpu_init"], cpu, 0)
setw(cpu + 28 * 4, gp)
if sp:
    setw(cpu + 29 * 4, sp + offset)
    setw(cpu + 30 * 4, sp + offset)
# psx_cpu_t starts with 32 registers followed by opcode, pc, next_pc and saved_pc.
pc_field = cpu + 33 * 4
setw(pc_field, entry)
setw(pc_field + 4, entry + 4)
count = 0
stop_reason = None


def cycle(uc, pc, n, _):
    global count, stop_reason
    guest = word(pc_field)
    if guest in (0x80000080, 0xBFC00180):
        cause = (word(cpu + 180 + 13 * 4) >> 2) & 31
        epc = word(cpu + 180 + 14 * 4)
        stop_reason = (
            f"BIOS exception vector {guest:#010x}, exception code {cause}, guest EPC {epc:#010x}"
        )
        if cause == 8:
            stop_reason += f", syscall argument {word(cpu + 4 * 4):#x}"
        uc.emu_stop()
        return
    if (guest & 0x1FFFFFFF) in (0xA0, 0xB0, 0xC0):
        stop_reason = f"BIOS vector {guest:#010x}, function {word(cpu + 9 * 4):#04x}"
        arg = word(cpu + 4 * 4) & 0x1FFFFFFF
        if guest & 0x1FFFFFFF == 0xA0 and word(cpu + 9 * 4) == 0 and arg < 0x200000 - 128:
            data = bytes(u.mem_read(ram + arg, 128)).split(b"\0")[0]
            if data and all(32 <= ch < 127 for ch in data):
                stop_reason += f" (path {data.decode()!r})"
        uc.emu_stop()
        return
    count += 1


def access(uc, pc, n, name):
    global stop_reason
    a = uc.reg_read(UC_ARM_REG_R1) & 0x1FFFFFFF
    if (
        a >= 0x200000
        and not 0x1F800000 <= a < 0x1F800400
        and a not in (0x1F801070, 0x1F801810, 0x1F801814)
    ):
        stop_reason = (
            f"{name} at unmapped guest address {a:#010x} from guest PC {word(pc_field + 8):#010x}"
        )
        uc.emu_stop()


for name, handler in [
    ("psx_cpu_cycle", cycle),
    *[(f"psx_bus_{op}{n}", access) for op in ("read", "write") for n in (8, 16, 32)],
]:
    a = m.syms[name] & ~1
    u.hook_add(UC_HOOK_CODE, handler, name, begin=a, end=a)
try:
    for batch in range(250):
        m.call(m.syms["core_frame"], 0)
        if u.mem_read(m.syms["failed"], 1) == b"\1":
            stop_reason = "unsupported core operation"
            break
except AssertionError:
    if not stop_reason:
        raise
print(f"Crash Bandicoot PAL SCES-00344, {size:,} executable bytes, entry {entry:#010x}.")
print(f"{count:,} guest instructions. First boundary: {stop_reason or 'instruction budget'}.")
assert count > 1 and stop_reason
