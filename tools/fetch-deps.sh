#!/bin/sh
# Fetch the ARM newlib runtime and libstdc++ headers the cores link against (Debian packages, arch "all").
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
POOL=https://deb.debian.org/debian/pool/main
get() { # url sha256 destdir
  tmp=$(mktemp -d); curl -fsSL -o "$tmp/p.deb" "$1"
  echo "$2  $tmp/p.deb" | shasum -a 256 -c - >/dev/null
  mkdir -p "$3"; (cd "$tmp" && ar x p.deb data.tar.xz && tar -xJf data.tar.xz -C "$3"); rm -rf "$tmp"
}
get $POOL/n/newlib/libnewlib-arm-none-eabi_4.5.0.20241231-1_all.deb \
    b444760d62896f03db89d6db94936929f300b72445763557fa94da32b7732f51 "$ROOT/.deps/nano-newlib"
get $POOL/n/newlib/libnewlib-dev_4.5.0.20241231-1_all.deb \
    feb2ed49a464b0346e42c3506088a41025273bff5f8e6bc5777afeac3704b3c1 "$ROOT/.deps/nano-newlib"
get "$POOL/libs/libstdc++-arm-none-eabi/libstdc++-arm-none-eabi-dev_14.2.rel1-1+29_all.deb" \
    2523955f5f08466fad8166e78b78bc0d3ee4a19f0d52d97f7960a1fcbf261e81 "$ROOT/build/nano-n64/headers"
echo "newlib and libstdc++ headers installed"
