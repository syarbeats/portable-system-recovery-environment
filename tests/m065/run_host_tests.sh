#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m031/framebuffer.c" "$ROOT/kernel/src/m032/graphics.c" "$ROOT/kernel/src/m033/font.c" "$ROOT/kernel/src/m062/ui3d.c" \
  "$ROOT/tests/m065/test_ui3d.c" -o "$T/t"
"$T/t"
