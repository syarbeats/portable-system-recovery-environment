#!/bin/sh
# M075 FAT32 writer: images from mkfs.fat, results checked with fsck.fat and mtools (dosfstools, mtools).
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
for tool in mkfs.fat fsck.fat mcopy mdir mmd; do
    command -v "$tool" >/dev/null 2>&1 || { echo "M075: $tool missing (sudo apt install dosfstools mtools)"; exit 1; }
done
export MTOOLS_SKIP_CHECK=1
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$ROOT/kernel/include" "$ROOT/kernel/src/m075/fatw.c" "$ROOT/tests/m075/test_fatw.c" -o "$TMP/test_fatw"
"$TMP/test_fatw" "$TMP"
