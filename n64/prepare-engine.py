"""Stage the pinned emulator source and ARM C++ headers for the Nano experiment."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile
import urllib.request

src = Path(__file__).resolve().parent
root = src.parents[2]
lab = root / "build/nano-n64"
lab.mkdir(parents=True, exist_ok=True)
commit = "db9c7de8c7a56e1b25cf32136deb09135f23ce2c"
repo = root / ".deps/nano-rokuyon"
if not repo.is_dir():
    subprocess.run(["git", "clone", "--no-checkout", "https://github.com/Hydr8gon/rokuyon", str(repo)], check=True)
if subprocess.run(["git", "-C", str(repo), "cat-file", "-e", commit], capture_output=True).returncode:
    subprocess.run(["git", "-C", str(repo), "fetch", "--depth=1", "origin", commit], check=True)
patch = src / "nano.patch"
stamp = commit + " " + hashlib.sha256(patch.read_bytes()).hexdigest()
port = lab / "port"
if not (port / ".version").is_file() or (port / ".version").read_text() != stamp:
    with tempfile.TemporaryDirectory(dir=lab) as scratch:
        staged = Path(scratch)
        tarball = staged / "source.tar"
        subprocess.run(["git", "-C", str(repo), "archive", "-o", str(tarball), commit, "src"], check=True)
        subprocess.run(["tar", "-xf", str(tarball), "-C", str(staged)], check=True)
        subprocess.run(["git", "apply", "--whitespace=nowarn", str(patch)], cwd=staged, check=True)
        port.mkdir(exist_ok=True)
        shutil.copytree(staged / "src", port / "src", dirs_exist_ok=True)
        (port / ".version").write_text(stamp)
headers = lab / "headers"
if not (headers / "usr/include/newlib/c++/14.2.1/arm-none-eabi/bits/c++config.h").exists():
    url = "https://deb.debian.org/debian/pool/main/libs/libstdc++-arm-none-eabi/libstdc++-arm-none-eabi-dev_14.2.rel1-1+29_all.deb"
    archive = urllib.request.urlopen(url, timeout=45).read()
    if hashlib.sha256(archive).hexdigest() != "2523955f5f08466fad8166e78b78bc0d3ee4a19f0d52d97f7960a1fcbf261e81":
        raise ValueError("Unexpected Debian header package")
    with tempfile.TemporaryDirectory(dir=lab) as scratch:
        work = Path(scratch)
        (work / "headers.deb").write_bytes(archive)
        subprocess.run(["ar", "-x", "headers.deb"], cwd=work, check=True)
        headers.mkdir(exist_ok=True)
        subprocess.run(["tar", "-xf", str(work / "data.tar.xz"), "-C", str(headers)], check=True)
