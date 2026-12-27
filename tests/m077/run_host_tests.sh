#!/bin/sh
# M077 Realtek RTL8168 / RTL8139C+ driver against a model of the chip.
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$ROOT/kernel/include" "$ROOT/kernel/src/m077/rtl8168.c" "$ROOT/tests/m077/test_nic.c" -o "$TMP/test_nic"
"$TMP/test_nic"
