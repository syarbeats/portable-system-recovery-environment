#!/bin/sh
# M076 copy & paste on the real file layer: NTFS test image (C:) -> FAT32 USB stick image (mkfs.fat).
# Needs dosfstools, mtools, fdisk (sfdisk) and python3.
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
for tool in mkfs.fat fsck.fat mcopy mdir sfdisk python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "M076: $tool missing (sudo apt install dosfstools mtools fdisk)"; exit 1; }
done
export MTOOLS_SKIP_CHECK=1
gzip -dc "$ROOT/tests/m071/ntfs_4k.img.gz" > "$TMP/ntfs_4k.img"
# a 96 MiB USB stick: MBR, one FAT32 partition from sector 2048
truncate -s 96M "$TMP/usb.img"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$TMP/usb.img"
mkfs.fat -F 32 -s 8 -n PSRE-STICK --offset 2048 "$TMP/usb.img" >/dev/null 2>&1
S="$ROOT/kernel/src"
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-format-truncation -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$ROOT/kernel/include" "$S/m006/fat32_fs.c" "$S/m005/fat32.c" "$S/m071/ntfs.c" "$S/m071/volumes.c" \
  "$S/m075/fatw.c" "$S/m076/copy.c" "$S/m072/clock.c" "$ROOT/tests/m072/cmos_stub.c" \
  "$ROOT/tests/m076/test_copy.c" -o "$TMP/test_copy"
"$TMP/test_copy" "$TMP/ntfs_4k.img" "$ROOT/tests/m071/ntfs_4k.expected" "$TMP/usb.img" "$TMP"
