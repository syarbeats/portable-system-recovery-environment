#!/bin/sh
# Builds a virtual GPT disk with an NTFS "Windows" volume full of harmless test findings for the M073
# malware scanner: the EICAR test file, tiny do-nothing PE files with suspicious names and places, registry
# hives with suspicious Run/Winlogon/IFEO entries, a scheduled task and a hosts file. No real malware.
#
# Needs: ntfs-3g (mkntfs + FUSE mount, so run as root), fdisk (sfdisk), python3 and python3-hivex
#   sudo apt install ntfs-3g fdisk python3-hivex
# Output:
#   build/psre-scan-test.img          the disk (use: make run QEMU_SATA_DISK=./build/psre-scan-test.img)
#   build/psre-scan-test.expected     findings a full scan should report (severity, name, location)
#   build/scan-test-signatures/       test signatures (also on the disk in C:\PSRE-Signatures)
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OUT="$ROOT/build"
WORK="$(mktemp -d)"
trap 'umount "$WORK/mnt" 2>/dev/null || true; rm -rf "$WORK"' EXIT INT TERM
mkdir -p "$OUT" "$WORK/tree" "$WORK/mnt"
rm -rf "$OUT/scan-test-signatures"
python3 "$ROOT/tests/m073/make_samples.py" "$WORK/tree" "$OUT/scan-test-signatures" > "$OUT/psre-scan-test.expected"
mkdir -p "$WORK/tree/PSRE-Signatures"
cp "$OUT/scan-test-signatures/"* "$WORK/tree/PSRE-Signatures/"

truncate -s 126M "$WORK/part.img"
mkntfs -q -F -f -L Windows "$WORK/part.img" >/dev/null 2>&1
ntfs-3g "$WORK/part.img" "$WORK/mnt"
cp -r "$WORK/tree/." "$WORK/mnt/"
sync
umount "$WORK/mnt"

rm -f "$OUT/psre-scan-test.img"
truncate -s 128M "$OUT/psre-scan-test.img"
printf 'label: gpt\nstart=2048, size=258048, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\n' |
    sfdisk -q "$OUT/psre-scan-test.img"
dd if="$WORK/part.img" of="$OUT/psre-scan-test.img" bs=1M seek=1 conv=notrunc status=none
echo "built build/psre-scan-test.img ($(wc -l < "$OUT/psre-scan-test.expected") expected findings)"
