#!/bin/sh
# Builds the real input->shell->app stack on the host and opens File Explorer from the PSRE Start menu.
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
S="$ROOT/kernel/src"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
cc -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -w \
  -I "$ROOT/kernel/include" -I "$ROOT" -I "$S/m033" \
  "$S/m030/input.c" "$S/m031/framebuffer.c" "$S/m032/graphics.c" "$S/m033/font.c" "$S/m034/window.c" \
  "$S/m035/shell.c" "$S/m072/clock.c" "$ROOT/tests/m072/cmos_stub.c" "$S/m036/app.c" "$S/m037/widget.c" "$S/m038/container.c" "$S/m039/layout.c" \
  "$S/m040/controls.c" "$S/m041/recovery_manager.c" "$S/m042/file_explorer.c" "$S/m043/process.c" \
  "$S/m061/terminal.c" "$S/m062/ui3d.c" "$S/m067/diag.c" \
  "$S/m074/scan_app.c" "$S/m073/hash.c" "$S/m073/pe.c" "$S/m073/sigdb.c" "$S/m073/heur.c" "$S/m073/reg.c" \
  "$S/m073/scan.c" -DFAKEFS_NO_VOLUME_API "$ROOT/tests/m073/fakefs.c" \
  "$ROOT/tests/common/m076_stub.c" "$ROOT/tests/common/m049_storage_stub.c" "$ROOT/tests/m042/test_gui_launch.c" -o "$TMP/test_gui_launch"
# a sample drive for the Malware Scan window (harmless test files, see tests/m073/make_samples.py)
PSRE_HIVES=prebuilt python3 "$ROOT/tests/m073/make_samples.py" "$TMP/drive" "$TMP/sigs" > /dev/null
export PSRE_SCAN_DRIVE="$TMP/drive"
for size in "2560 1440" "1920 1080" "1680 1050" "1600 900" "1440 900" "1366 768" "1280 1024" "1280 720" "1024 768" "800 600" "640 480"; do
  # shellcheck disable=SC2086
  "$TMP/test_gui_launch" $size 1
done
"$TMP/test_gui_launch" 1024 768 0      # volume not mounted
