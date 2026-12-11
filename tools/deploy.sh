#!/bin/sh
# Copy a staged app (tools/stage.sh) onto a mounted iPod. Every file it replaces is
# kept beside the new one as <name>.prev-<timestamp>; files that are already the same
# are left alone. Games, saves and settings.bin are never touched.
# Usage: tools/deploy.sh stable|beta [--skip <Console>]... [ipod mount, default /Volumes/iPod]
# Undo:  rename the .prev-<timestamp> files back.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MODE=${1:-}; shift || true
SKIP=" "
IPOD=/Volumes/iPod
while [ $# -gt 0 ]; do
  case "$1" in
    --skip) SKIP="$SKIP$2 "; shift 2 ;;
    *) IPOD=$1; shift ;;
  esac
done
case "$MODE" in stable|beta) ;; *) echo "usage: tools/deploy.sh stable|beta [--skip <Console>]... [ipod mount]" >&2; exit 1 ;; esac
SRC=$ROOT/build/stage-$MODE/Apps
[ -d "$SRC" ] || { echo "nothing staged: run tools/stage.sh $MODE first" >&2; exit 1; }
[ -d "$IPOD/Apps" ] || { echo "no iPod at $IPOD (expected $IPOD/Apps)" >&2; exit 1; }
TS=$(date +%Y%m%d-%H%M%S)
cd "$SRC"
find . -type f | sort | while read -r f; do
  f=${f#./}
  console=$(echo "$f" | awk -F/ '$1=="Data" && NF==4 {print $3}')
  case "$SKIP" in *" $console "*) [ -n "$console" ] && { echo "skip  $f"; continue; } ;; esac
  dst=$IPOD/Apps/$f
  if [ -f "$dst" ] && cmp -s "$f" "$dst"; then echo "same  $f"; continue; fi
  mkdir -p "$(dirname "$dst")"
  [ -f "$dst" ] && mv "$dst" "$dst.prev-$TS"
  cp "$f" "$dst"
  echo "copy  $f"
done
sync
echo "done; replaced files kept as *.prev-$TS. Eject the iPod before unplugging it."
