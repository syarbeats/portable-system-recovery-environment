#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -I "$ROOT/kernel/include" -I "$ROOT" \
  "$ROOT/kernel/src/m068/ps2.c" "$ROOT/tests/m068/test_ps2.c" -o "$T/t"
"$T/t"
