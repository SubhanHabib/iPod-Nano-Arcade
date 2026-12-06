"""Collect timing records from the mounted Nano after running both test apps."""
import argparse
import hashlib
import json
import plistlib
import subprocess
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("volume", type=Path)
parser.add_argument("installation", type=Path, help="verified installed.json for this Nano")
args = parser.parse_args()
install = json.loads(args.installation.read_text())
disk = plistlib.loads(subprocess.check_output(["diskutil", "info", "-plist", str(args.volume)]))
if disk["VolumeUUID"] != install["volume_uuid"] or disk.get("BusProtocol") != "USB":
    parser.error("Volume does not match the installed USB Nano")
out = args.installation.parent / "device-results"
out.mkdir(exist_ok=True)
for name, expected in install["files"].items():
    if name.endswith(".hbapp") and hashlib.sha256((args.volume / name).read_bytes()).hexdigest() != expected:
        parser.error(f"Installed payload changed: {name}")
results = {}
for name in ("native", "pcsx"):
    f = args.volume / "Data/Crash" / (name + "-run.txt")
    if not f.is_file():
        results[name] = {"stage": "no device log"}
        continue
    blob = f.read_bytes()
    (out / f.name).write_bytes(blob)
    values = dict(line.split("=", 1) for line in blob.decode("ascii").splitlines())
    for key, value in list(values.items()):
        if value.lstrip("-").isdigit():
            values[key] = int(value)
    us, pictures = values["beach_us"], values["changed_pictures"]
    valid = (33900000 <= values["start_z"] <= 34000000 and 29900000 <= values["end_z"] <= 30000000
             and 0 < pictures <= values["updates"] and us > 0)
    if valid:
        values["game_picture_fps"] = pictures * 1000000 / us
    if name == "native":
        values["jungle_verified"] = (values["stage"] == "pass" and values["levels_seen"] == 5
                                     and values["level"] == 12 and values["jungle_moved"] == 1
                                     and values["jungle_idle_z"] - values["jungle_z"] > 65536)
    results[name] = values
if all("game_picture_fps" in run for run in results.values()):
    results["native_speedup"] = results["native"]["game_picture_fps"] / results["pcsx"]["game_picture_fps"]
report = json.dumps(results, indent=2)
(out / "results.json").write_text(report + "\n")
print(report)
