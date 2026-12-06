"""Exercise the packaged GBA module, real SRAM access, cold Home and the on-device A/B path."""
import argparse
import json
import runpy
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
from check import color

api = runpy.run_path(str(here.parent / "check-arcade.py"))
Arcade, Disk = api["Arcade"], api["Disk"]
args = argparse.ArgumentParser()
args.add_argument("mode", choices=["saves", "bench"])
args.add_argument("out", type=Path)
args.add_argument("--test-recovery", action="store_true", help="inject a bad first checkpoint to exercise the hardware fallback sequence")
args = args.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
disk = Disk(args.out)
def open_game(disk):
    app = Arcade(disk, largest_block=4<<20, heap_blocks=[4<<20, 2<<20, 1<<20])
    app.choose("advance")
    app.select_game(0)
    app.ticks(7)
    return app

if args.mode == "bench":
    disk["/Data/Advance/Game.gba"] = (here.parents[2]/"build/handheld/games/Goodboy.gba").read_bytes()
    app = Arcade(disk, largest_block=4<<20, heap_blocks=[4<<20, 3<<20, 1<<20])
    app.core = "advance"
    app.ticks(1)
    app.ticks(1, (100, 332))
    app.ticks(1)
    for i in range(3700):
        app.ticks(1)
        if args.test_recovery and app.word(app.syms["test_phase"]) == 1 and app.word(app.syms["frame"]) == 900:
            assert app.word(app.syms["test_phase"]) == 1
            app.u.mem_write(app.syms["results"]+8, b"\0"*4)
        if i % 200 == 0: print("tick", i, "core", app.word(app.syms["test_phase"]), flush=True)
        if "/Data/Advance/goodboy-fps.bin" in disk:
            if app.word(app.syms["test_phase"]) == 3:
                prior = list(struct.iter_unpack("<5I", disk["/Data/Advance/goodboy-fps.bin"]))
                assert prior[1][0] == 360 and prior[0][0] == 0, prior
            if not app.word(app.syms["test_phase"]): break
    data = disk["/Data/Advance/goodboy-fps.bin"]
    rows = list(struct.iter_unpack("<5I", data))
    assert rows[0][0] == rows[1][0] == 360 and all(r[1] for r in rows[:2]), rows
    assert rows[0][2:] == (0 if args.test_recovery else 0x085eddeb, 0x169e8e32, 0x82f07bdc), rows
    assert rows[1][2:] == (0x2492418d, 0x1a2dc556, 0x0e997719), rows
    if len(rows) == 3:
        assert rows[2][0] == 360 and rows[2][2:] == (0x7f03775a,0xbc9d7c75,0x94940b34), rows
        assert "/Data/Advance/gpsp-int-diag.bin" in disk
    for mode in ("jit", "int"):
        key = f"/Data/Advance/gpsp-{mode}-diag.bin"
        if key in disk: (args.out/f"simulator-{mode}-diag.bin").write_bytes(disk[key])
    assert "/Data/Advance/gpsp-jit-diag.bin" in disk
    assert not app.module_loaded() and not app.allocations and not any(k.endswith(".sav") for k in disk)
    print("Both routes matched. Simulator clock, excluded from hardware FPS.", rows)
    (args.out/("simulator-recovery.json" if args.test_recovery else "simulator-route.json")).write_text(json.dumps(rows))
else:
    from check import Machine
    with tempfile.TemporaryDirectory() as tmp:
        obj, rom = Path(tmp)/"probe.o", Path(tmp)/"probe.gba"
        subprocess.run(["arm-none-eabi-as", "-mcpu=arm7tdmi", here.parent/"advance/sram-test.s", "-o", obj], check=True)
        subprocess.run(["arm-none-eabi-objcopy", "-j", ".text", "-O", "binary", obj, rom], check=True)
        cart = rom.read_bytes()
    disk["/Data/Advance/library.txt"] = b"Save probe\n"
    disk["/Data/Advance/Games/00/cart.bin"] = cart
    # Same touch events a player uses. The probe reads/writes the GBA cartridge bus.
    old = Machine("advance", {"/Data/Advance/Game.gba": cart})
    old.ticks(6, (407,192)); old.ticks(1); old.ticks(1,(413,120))
    save_path, record = next((k,v) for k,v in old.files.items() if k.endswith(".sav"))
    assert len(record)==0x22008 and record[8]==0x5a
    disk[save_path] = record
    green, red = (0,251,0), (255,0,0)
    a = open_game(disk)
    assert color(a.rgb(),216,90) == green, (color(a.rgb(),216,90), bytes(a.u.mem_read(a.module["gamepak_backup"],8)), a.word(a.module["gpsp_frames"]), a.word(a.module["backup_type"]))
    a.ticks(3, (366,216)); a.ticks(1); a.ticks(1,(413,120))
    assert color(a.rgb(),216,90) == red
    a.home()
    a = open_game(disk)
    assert color(a.rgb(),216,90) == red
    a.ticks(2, (407,192)); a.home()
    a = open_game(disk)
    assert color(a.rgb(),216,90) == green, (color(a.rgb(),216,90), bytes(a.u.mem_read(a.module["gamepak_backup"],8)), a.word(a.module["gpsp_frames"]), a.word(a.module["backup_type"]))
    a.home()
    legacy_files = {k:v for k,v in disk.items() if k.endswith(".sav")}
    legacy_files["/Data/Advance/Game.gba"] = cart
    old = Machine("advance", legacy_files); old.ticks(6)
    assert color(old.rgb(),216,90) == (0,255,0)
    latest = max((k for k in disk if k.endswith(".sav")), key=lambda k: struct.unpack_from("<I",disk[k])[0])
    disk[latest] = disk[latest][:37]
    a = open_game(disk)
    assert color(a.rgb(),216,90) == red
    a.home()
    print("44VBA save loaded in Arcade gpSP. Save icon, Home autosave, cold loads, 44VBA readback and truncated slot recovery passed.")
    # Use the live gpSP cartridge protocol handlers as well as the save adapter.
    # Confirm both parts of a legacy record survive writes to either chip.
    from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
    from check import REGS, STOP
    def arm(app, name, *values):
        app.u.reg_write(UC_ARM_REG_SP, app.sp)
        app.u.reg_write(UC_ARM_REG_LR, STOP | 1)
        for reg, value in zip(REGS, values): app.u.reg_write(reg,value)
        app.u.emu_start(app.module[name], STOP, timeout=1_000_000)
        assert app.u.reg_read(UC_ARM_REG_PC)==STOP
        return app.u.reg_read(REGS[0])

    def bits(num, count):
        return [(num >> k) & 1 for k in reversed(range(count))]
    def eeprom_command(app, command):
        for value in command: arm(app, "write_eeprom", 0, value)
    for sig, high in ((b"EEPROM_V124", False), (b"FLASH1M_V103", True)):
        payload = bytearray(cart)
        where=payload.index(b"SRAM_V113")
        payload[where:where+len(sig)] = sig
        rom=bytes(payload)
        legacy={"/Data/Advance/Game.gba":rom}
        writer=Machine("advance",legacy)
        pointer=writer.call(writer.syms["core_battery"],writer.sp-128)
        offset=0x10567 if high else 0x20000+13*8
        original=b"OldSave!"
        updated=b"NewSave!"
        writer.u.mem_write(pointer+offset,original)
        assert writer.call(writer.syms["battery_write"])
        for key in list(disk):
            if key.endswith(".sav"): del disk[key]
        disk.update({k:v for k,v in legacy.items() if k.endswith(".sav")})
        disk["/Data/Advance/Games/00/cart.bin"]=rom
        a=open_game(disk)
        if high:
            def flash_command(byte):
                for addr, val in [(0x5555,0xaa),(0x2aaa,0x55),(0x5555,byte)]:
                    arm(a,"write_backup",addr,val)
            flash_command(0xb0)
            arm(a,"write_backup",0,1)
            assert bytes(arm(a,"read_backup",0x567+i) for i in range(8))==original
            for i,byte in enumerate(updated):
                flash_command(0xa0)
                arm(a,"write_backup",0x567+i,byte)
        else:
            addrbits=bits(13,6 if a.word(a.module["eeprom_size"])==1 else 14)
            eeprom_command(a,[1,1]+addrbits+[0])
            result=[arm(a,"read_eeprom") for _ in range(68)]
            assert result[4:]==[bit for byte in original for bit in bits(byte,8)]
            eeprom_command(a,[1,0]+addrbits+[bit for byte in updated for bit in bits(byte,8)]+[0])
        a.home()
        legacy.update({k:v for k,v in disk.items() if k.endswith(".sav")})
        reader=Machine("advance",legacy)
        pointer=reader.call(reader.syms["core_battery"],reader.sp-128)
        assert reader.u.mem_read(pointer+offset,8)==updated
        print(sig.decode(), "legacy to gpSP bus read/write to legacy passed")
