#!/bin/sh
# M073 malware scanner host tests: unit tests (hashes, signature formats, PE, heuristics, registry) and the
# scan engine end to end on a generated sample drive (see make_samples.py).
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
S="$ROOT/kernel/src/m073"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
CFLAGS="-std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined"
# shellcheck disable=SC2086
cc $CFLAGS -I"$ROOT/kernel/include" "$S/hash.c" "$S/pe.c" "$S/sigdb.c" "$S/heur.c" "$S/reg.c" \
  "$ROOT/tests/m073/test_m073.c" -o "$TMP/unit"
M073_DIR="$ROOT/tests/m073" "$TMP/unit"
PSRE_HIVES=prebuilt python3 "$ROOT/tests/m073/make_samples.py" "$TMP/drive" "$TMP/sigs" > "$TMP/expected"
# shellcheck disable=SC2086
cc $CFLAGS -I"$ROOT/kernel/include" "$S/hash.c" "$S/pe.c" "$S/sigdb.c" "$S/heur.c" "$S/reg.c" "$S/scan.c" \
  "$ROOT/tests/m073/fakefs.c" "$ROOT/tests/m073/test_scan.c" -o "$TMP/scan"
"$TMP/scan" "$TMP/drive" "$TMP/sigs" "$TMP/expected"
