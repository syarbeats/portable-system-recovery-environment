#!/usr/bin/env bash
# M071 NTFS host tests (needs only cc and gzip; the NTFS images are committed).
#   - engine vs. manifest written by ntfs-3g (every file's size and CRC32), on 4 KiB and 64 KiB cluster volumes
#   - targeted checks: lookups, DOS aliases, sparse/compressed/fragmented reads, $MFTMirr fallback, errors
#   - corruption fuzzing under AddressSanitizer/UBSan
#   - the real M006/M007/M008 shell layer + partition scanner on GPT, MBR+EBR and USB disks
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
FLAGS=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
       -I "$ROOT/kernel/include")
for image in ntfs_4k ntfs_64k fat32; do
    gunzip -c "$ROOT/tests/m071/$image.img.gz" > "$T/$image.img"
done

cc "${FLAGS[@]}" "$ROOT/kernel/src/m071/ntfs.c" "$ROOT/tests/m071/test_ntfs.c" -o "$T/test_ntfs"
for variant in 4k 64k; do
    "$T/test_ntfs" "$T/ntfs_$variant.img" manifest | sort > "$T/manifest_$variant.txt"
    diff -u "$ROOT/tests/m071/ntfs_$variant.expected" "$T/manifest_$variant.txt"
    echo "manifest ($variant): $(wc -l < "$T/manifest_$variant.txt") entries match"
    "$T/test_ntfs" "$T/ntfs_$variant.img" checks "$variant"
done
"$T/test_ntfs" "$T/ntfs_64k.img" fuzz "${M071_FUZZ_ROUNDS:-60}"

cc "${FLAGS[@]}" "$ROOT/kernel/src/m006/fat32_fs.c" "$ROOT/kernel/src/m005/fat32.c" \
    "$ROOT/kernel/src/m071/ntfs.c" "$ROOT/kernel/src/m071/volumes.c" "$ROOT/tests/m071/test_fs_integration.c" \
    -o "$T/test_fs_integration"
# A FAT32 volume with a multi-cluster file, for the node API's FAT32 read path (needs dosfstools + mtools).
FAT_BIG=""
if command -v mkfs.fat >/dev/null 2>&1 && command -v mcopy >/dev/null 2>&1; then
    truncate -s 40M "$T/fat_big.img"
    mkfs.fat -F 32 -s 8 -n BIGFAT "$T/fat_big.img" >/dev/null
    python3 -c "import random,sys; random.seed(71); sys.stdout.buffer.write(random.randbytes(300001))" > "$T/BIG.BIN"
    mcopy -i "$T/fat_big.img" "$T/BIG.BIN" ::/BIG.BIN
    FAT_BIG="$T/fat_big.img $(python3 -c "import zlib; print('%08X' % zlib.crc32(open('$T/BIG.BIN','rb').read()))")"
fi
# shellcheck disable=SC2086
"$T/test_fs_integration" "$T/ntfs_4k.img" "$T/ntfs_64k.img" "$T/fat32.img" \
    "$ROOT/tests/m071/ntfs_4k.expected" "$ROOT/tests/m071/ntfs_64k.expected" $FAT_BIG
echo "M071 host tests: PASS"
