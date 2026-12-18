#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cc -std=c11 -Wall -Wextra -Werror -ffreestanding -I "$ROOT/kernel/include" \
  -DPSRE_M049_ENABLE_AUTOSTART=0 -fsyntax-only "$ROOT/kernel/src/m049/usb_gui.c"
grep -q 'psre_m049_initialize' "$ROOT/kernel/src/main.c"
grep -q 'm049-poll' "$ROOT/kernel/src/m006/cli.c"
grep -q 'PSRE_M049_ENABLE_AUTOSTART' "$ROOT/kernel/src/m049/usb_gui.c"
echo '[PASS] M049 safe-default integration syntax and boot/CLI wiring'

# Regression: one click on the PSRE button must open the Start menu (no double dispatch in psre_m049_poll).
S="$ROOT/kernel/src"
cc -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -w \
  -I "$ROOT/kernel/include" -I "$ROOT" -I "$S/m033" \
  "$S/m030/input.c" "$S/m031/framebuffer.c" "$S/m032/graphics.c" "$S/m033/font.c" "$S/m034/window.c" \
  "$S/m035/shell.c" "$S/m072/clock.c" "$ROOT/tests/m072/cmos_stub.c" "$ROOT/tests/common/m074_stub.c" "$S/m036/app.c" "$S/m037/widget.c" "$S/m038/container.c" "$S/m039/layout.c" \
  "$S/m040/controls.c" "$S/m061/terminal.c" "$S/m062/ui3d.c" "$S/m067/diag.c" \
  "$ROOT/tests/common/m049_storage_stub.c" "$ROOT/tests/m049/test_poll_dispatch.c" -o "$TMP/test_poll_dispatch"
"$TMP/test_poll_dispatch"
