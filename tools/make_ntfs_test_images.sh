#!/bin/sh
# Rebuilds the NTFS test images used by tests/m071 (M071 NTFS engine).
#
# Needs: root (for the FUSE mount), ntfs-3g (mkntfs, ntfs-3g), attr (setfattr), dosfstools, mtools, python3, gzip.
#   sudo apt install ntfs-3g attr dosfstools mtools
#   sudo tools/make_ntfs_test_images.sh
#
# Output (committed, so the host tests do not need root or ntfs-3g):
#   tests/m071/ntfs_4k.img.gz   + tests/m071/ntfs_4k.expected
#   tests/m071/ntfs_64k.img.gz  + tests/m071/ntfs_64k.expected
#   tests/m071/fat32.img.gz     (small FAT32 volume, used as an EFI System Partition in the partition tests)
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
OUT="$ROOT/tests/m071"
WORK="$(mktemp -d)"
trap 'umount "$WORK/mnt" 2>/dev/null || true; rm -rf "$WORK"' EXIT
mkdir -p "$OUT" "$WORK/mnt"

# Python helper: fills the mounted volume, then writes the manifest the host test compares against.
cat > "$WORK/fill.py" <<'PY'
import os, random, sys, zlib
mnt, variant, manifest = sys.argv[1], sys.argv[2], sys.argv[3]
rng = random.Random(4711)          # deterministic content
def rnd(n): return bytes(rng.getrandbits(8) for _ in range(n))   # incompressible; used sparingly
def pat(n, tag):
    # Position-stamped text: compresses well in the .gz, but any misplaced byte changes the CRC.
    out = bytearray()
    while len(out) < n:
        out += b"%s@%010d|" % (tag.encode(), len(out))
    return bytes(out[:n])
def write(path, data):
    full = os.path.join(mnt, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f: f.write(data)

write("README.TXT", b"PSRE NTFS test volume\r\nRead-only access check.\r\n")
write("empty.txt", b"")
write("Long File Name With Spaces.txt", b"long name\n" * 50)
write("Ünïcödé-名前-\U0001F600.txt", b"unicode name\n")   # non-ASCII -> '?'
write("Exactly4096.bin", rnd(4096))
write("Documents/Report 2026.docx", pat(200_000, "doc"))
write("Documents/Sub/Deep/Deeper/nested.txt", b"nested file at depth 4\n")
write("big.bin", pat((1024 * 1024 if variant == "4k" else 512 * 1024) + 123, "big"))
count = 3000 if variant == "4k" else 600       # enough names for a multi-level index B+ tree
for i in range(count):
    write("Photos/IMG_%05d.jpg" % i, pat(64 + (i * 37) % 900, "p%d" % i))
# Fragmented file: write it backwards, one cluster at a time. Every cluster becomes its own extent, so the
# runlist overflows the MFT record and the file gets an $ATTRIBUTE_LIST with several extension records.
chunk = 4096 if variant == "4k" else 65536
blocks = 900 if variant == "4k" else 40
data = pat(blocks * chunk - 1000, "frag")
fd = os.open(os.path.join(mnt, "fragmented.bin"), os.O_CREAT | os.O_WRONLY, 0o644)
for i in reversed(range(blocks)):
    os.pwrite(fd, data[i * chunk:(i + 1) * chunk], i * chunk); os.fsync(fd)
os.close(fd)
# Sparse file: 20 MiB with data only near the start and the end.
with open(os.path.join(mnt, "sparse.bin"), "wb") as f:
    f.write(b"SPARSE-START"); f.seek(20 * 1024 * 1024 - 9); f.write(b"SPARSE-END")
if variant == "4k":
    os.makedirs(os.path.join(mnt, "Compressed"))
    os.system("setfattr -h -v 0x00000800 -n system.ntfs_attrib_be '%s'" % os.path.join(mnt, "Compressed"))
    text = b"".join(b"line %06d: the quick brown fox jumps over the lazy dog\n" % i for i in range(9000))
    write("Compressed/log.txt", text)                         # compresses well (LZNT1)
    write("Compressed/mixed.bin", text[:70000] + rnd(70000) + text[:50000])  # compressed + raw units
    write("Compressed/tiny.txt", b"tiny\n")
    # DOS 8.3 alias for a long name, and a hidden file.
    os.system("setfattr -h -v 'LONGFI~1.TXT' -n system.ntfs_dos_name '%s'" %
              os.path.join(mnt, "Long File Name With Spaces.txt"))
    write("hidden.txt", b"hidden\n")
    os.system("setfattr -h -v 0x00000002 -n system.ntfs_attrib_be '%s'" % os.path.join(mnt, "hidden.txt"))

def ascii_name(name):
    return "".join(c if 0x20 <= ord(c) < 0x7F else "?" for c in name)
lines = []
for dirpath, dirnames, filenames in os.walk(mnt):
    rel = os.path.relpath(dirpath, mnt)
    rel = "" if rel == "." else "/" + ascii_name(rel)
    for d in dirnames:
        lines.append("D %s/%s" % (rel, ascii_name(d)))
    for n in filenames:
        data = open(os.path.join(dirpath, n), "rb").read()
        lines.append("F %s/%s %d %08X" % (rel, ascii_name(n), len(data), zlib.crc32(data) & 0xFFFFFFFF))
with open(manifest, "w") as m:
    m.write("\n".join(sorted(lines)) + "\n")
PY

build() {   # build VARIANT CLUSTER_BYTES SIZE
    img="$WORK/ntfs_$1.img"
    truncate -s "$3" "$img"
    mkntfs -q -F -f -L "PSRE-NTFS-$1" -c "$2" "$img" >/dev/null 2>&1
    ntfs-3g -o compression "$img" "$WORK/mnt"
    python3 "$WORK/fill.py" "$WORK/mnt" "$1" "$OUT/ntfs_$1.expected"
    sync
    umount "$WORK/mnt"
    gzip -9 -n -c "$img" > "$OUT/ntfs_$1.img.gz"
    echo "built tests/m071/ntfs_$1.img.gz ($(wc -l < "$OUT/ntfs_$1.expected") manifest lines)"
}
build 4k 4096 32M
build 64k 65536 32M

# FAT32 volume (34 MiB is the smallest size mkfs.fat accepts for FAT32 with 512-byte clusters).
fat="$WORK/fat32.img"
truncate -s 34M "$fat"
mkfs.fat -F 32 -s 1 -n PSREFAT "$fat" >/dev/null
printf 'EFI boot files\n' > "$WORK/BOOT.TXT"
mmd -i "$fat" ::/EFI
mcopy -i "$fat" "$WORK/BOOT.TXT" ::/BOOT.TXT
mcopy -i "$fat" "$WORK/BOOT.TXT" ::/EFI/BOOT.TXT
gzip -9 -n -c "$fat" > "$OUT/fat32.img.gz"
echo "built tests/m071/fat32.img.gz"
