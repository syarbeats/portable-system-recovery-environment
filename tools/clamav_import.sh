#!/bin/sh
# Copies ClamAV signature files into signatures/ so "make iso" puts them on the PSRE ISO as boot modules
# (or into another folder, to copy onto a USB stick and load with "scan load E:\clamav").
#
# usage: tools/clamav_import.sh [-o OUTPUT_DIR] FILE...
#   FILE: ClamAV databases: main.cvd, daily.cvd, bytecode.cvd, *.cld (as kept by freshclam, usually in
#         /var/lib/clamav), or already unpacked .hdb .hsb .mdb .msb .ndb .fp .sfp .ign2 files.
#
# Get the databases with ClamAV's own updater on any Linux PC:  sudo apt install clamav && sudo freshclam
#
# PSRE understands these ClamAV formats: .hdb/.hsb (file hashes), .mdb/.msb (PE section hashes), .ndb (byte
# patterns, most features), .fp/.sfp (allow lists), .ign2 (ignored names). ClamAV's logical (.ldb), YARA
# (.yar), container (.cdb), icon and bytecode signatures are skipped, so PSRE finds a part of what ClamAV
# itself finds. The full main+daily set needs about 1-2 GiB of RAM in PSRE (QEMU: make run QEMU_MEMORY=3G).
set -eu
OUT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)/signatures"
if [ "${1:-}" = "-o" ]; then
    OUT="$2"
    shift 2
fi
[ "$#" -gt 0 ] || { sed -n '2,15p' "$0"; exit 1; }
mkdir -p "$OUT"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT INT TERM
EXTS="hdb hdu hsb hsu mdb mdu msb msu ndb ndu fp sfp ign2"

copy_supported() { # copy_supported DIR PREFIX
    for ext in $EXTS; do
        for f in "$1"/*."$ext"; do
            [ -f "$f" ] || continue
            name="$(basename "$f")"
            cp "$f" "$OUT/$name"
            printf '  %-22s %8s lines\n' "$name" "$(grep -cv '^#' "$f" || true)"
        done
    done
}

for db in "$@"; do
    case "$db" in
        *.cvd|*.cld)
            # 512-byte text header ("ClamAV-VDB:..."), then a tar archive (gzip-compressed in .cvd files)
            head -c 11 "$db" | grep -q '^ClamAV-VDB:' || { echo "$db: not a ClamAV database" >&2; exit 1; }
            dir="$WORK/$(basename "$db")"
            mkdir -p "$dir"
            if ! tail -c +513 "$db" | tar -xzf - -C "$dir" 2>/dev/null; then
                tail -c +513 "$db" | tar -xf - -C "$dir"
            fi
            echo "$db:"
            copy_supported "$dir"
            ;;
        *)
            cp "$db" "$WORK/"
            echo "$db:"
            copy_supported "$WORK"
            rm -f "$WORK"/*.* 2>/dev/null || true
            ;;
    esac
done
echo "Signature files are in $OUT. Rebuild the ISO with: make iso"
