#!/bin/sh
# Host test of the save files: launcher/saves.c with the SDK's nano_saves.c.
set -e
cd "$(dirname "$0")"
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir "$t/disk"
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -I../../.deps/NanoOS/sdk/include test_saves.c -o "$t/test"
"$t/test" "$t/disk"
