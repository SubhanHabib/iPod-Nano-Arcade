#!/bin/sh
# Install the source and two soft-float runtime archives used by PS1 Lab.
set -eu
root=$(cd "$(dirname "$0")/../../../.." && pwd)
core="$root/.deps/nano-pcsx"
runtime="$root/.deps/nano-newlib"
commit=d6be29dbaf237327ddcc00fb20def311029e0504
mkdir -p "$runtime"
if [ ! -d "$core" ]; then
    git init -q "$core"
    git -C "$core" remote add origin https://github.com/notaz/pcsx_rearmed.git
    git -C "$core" fetch --depth=1 origin "$commit"
    git -C "$core" checkout -q --detach "$commit"
fi
if [ "$(git -C "$core" rev-parse HEAD)" != "$commit" ]; then
    echo "Expected PCSX-ReARMed $commit in $core" >&2
    exit 1
fi
git -C "$core" submodule update --init --depth=1 deps/libchdr deps/libretro-common frontend/libpicofe
cd "$runtime"
fetch() {
    target=$1
    package=$2
    checksum=$3
    if [ ! -f "$target" ]; then
        curl -fL --retry 2 -o "$target.tmp" "https://deb.debian.org/debian/pool/main/n/newlib/${package}_4.5.0.20241231-1_all.deb"
        printf '%s  %s\n' "$checksum" "$target.tmp" | shasum -a 256 -c -
        mv "$target.tmp" "$target"
    else
        printf '%s  %s\n' "$checksum" "$target" | shasum -a 256 -c -
    fi
}
fetch headers.deb libnewlib-dev feb2ed49a464b0346e42c3506088a41025273bff5f8e6bc5777afeac3704b3c1
fetch arm.deb libnewlib-arm-none-eabi b444760d62896f03db89d6db94936929f300b72445763557fa94da32b7732f51
ar -p headers.deb data.tar.xz | tar -xJf - ./usr/include/newlib ./usr/share/doc/libnewlib-dev/copyright
libs=./usr/lib/arm-none-eabi/newlib/thumb/nofp
ar -p arm.deb data.tar.xz | tar -xJf - "$libs/libc_nano.a" "$libs/libm.a"
