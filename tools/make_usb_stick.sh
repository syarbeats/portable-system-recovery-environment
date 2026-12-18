#!/bin/sh
# Makes a USB stick image for testing Copy & Paste in QEMU: an MBR disk with one FAT32 partition
# (like a stick formatted by Windows).
#   ./tools/make_usb_stick.sh [IMAGE] [SIZE_MIB]
#   make run QEMU_USB_DISK=./build/psre-usb.img
# Needs dosfstools (mkfs.fat) and fdisk (sfdisk). Afterwards: fsck.fat -n checks it, mtools reads it.
set -eu
IMG="${1:-build/psre-usb.img}"
SIZE="${2:-256}"
command -v mkfs.fat >/dev/null || { echo "mkfs.fat missing: sudo apt install dosfstools"; exit 1; }
command -v sfdisk >/dev/null || { echo "sfdisk missing: sudo apt install fdisk"; exit 1; }
mkdir -p "$(dirname "$IMG")"
rm -f "$IMG"
truncate -s "${SIZE}M" "$IMG"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$IMG"
mkfs.fat -F 32 -n PSRE-USB --offset 2048 "$IMG" >/dev/null
echo "$IMG: ${SIZE} MiB USB stick, FAT32 partition at sector 2048 (label PSRE-USB)"
echo "Run: make run QEMU_USB_DISK=$IMG"
echo "Check it afterwards: dd if=$IMG of=/tmp/part.img bs=512 skip=2048 && fsck.fat -n /tmp/part.img"
