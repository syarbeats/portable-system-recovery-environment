#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m012/xhci_caps.c" "$ROOT/tests/m069/test_scratchpad.c" -o "$T/t"
"$T/t"
