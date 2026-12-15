#!/bin/sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/psre_m072_test"
cc -std=gnu11 -Wall -Wextra -Werror -I"$ROOT/kernel/include" -DPSRE_DEFAULT_TZ='"+07:00"' \
  "$ROOT/kernel/src/m072/clock.c" "$ROOT/tests/m072/cmos_stub.c" "$ROOT/tests/m072/test_clock.c" -o "$OUT"
"$OUT"
rm -f "$OUT"
