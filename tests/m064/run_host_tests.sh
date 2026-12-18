#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -ffreestanding -DPSRE_M049_ENABLE_AUTOSTART=1 -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m049/usb_gui.c" "$ROOT/tests/common/m049_storage_stub.c" "$ROOT/tests/m064/test_m049_hotplug.c" -o "$T/t"
cc -std=gnu11 -Wall -Wextra -Werror -ffreestanding -DPSRE_M049_ENABLE_AUTOSTART=1 -DPS2_ONLY=1 -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m049/usb_gui.c" "$ROOT/tests/common/m049_storage_stub.c" "$ROOT/tests/m064/test_m049_hotplug.c" -o "$T/t2"
"$T/t2"
"$T/t"
