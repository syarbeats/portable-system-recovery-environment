#!/bin/sh
# M078 network stack on a simulated network (router with DHCP/DNS, lossy web server).
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT
S="$ROOT/kernel/src"
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-format-truncation -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$ROOT/kernel/include" -I"$ROOT" "$S/m078/net.c" "$S/m078/http.c" "$ROOT/tests/m078/test_net.c" -o "$TMP/test_net"
"$TMP/test_net"
