#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -ffreestanding -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m021/hid.c" "$ROOT/kernel/src/m028/mouse.c" "$ROOT/kernel/src/m024/mouse.c" \
  "$ROOT/tests/m063/test_hid_wireless.c" -o "$T/t"
"$T/t"
