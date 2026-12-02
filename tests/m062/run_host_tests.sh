#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -ffreestanding -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m018/usb_enumerate.c" "$ROOT/tests/m062/test_m018_lsfs.c" -o "$T/t"
"$T/t"
