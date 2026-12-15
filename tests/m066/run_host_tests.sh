#!/usr/bin/env bash
# Real GUI stack at several resolutions, built with AddressSanitizer + UBSan.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
S="$ROOT/kernel/src"
cc -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -w \
  -I "$ROOT/kernel/include" -I "$ROOT" -I "$S/m033" \
  "$S/m031/framebuffer.c" "$S/m032/graphics.c" "$S/m033/font.c" "$S/m034/window.c" "$S/m035/shell.c" "$S/m072/clock.c" "$ROOT/tests/m072/cmos_stub.c" "$ROOT/tests/common/m074_stub.c" \
  "$S/m036/app.c" "$S/m037/widget.c" "$S/m038/container.c" "$S/m039/layout.c" "$S/m040/controls.c" \
  "$S/m061/terminal.c" "$S/m062/ui3d.c" "$S/m067/diag.c" "$ROOT/tests/m066/test_desktop_integration.c" -o "$T/t"
for size in "1024 768" "800 600" "640 480" "1366 768" "1920 1080" "320 200"; do "$T/t" $size; done
