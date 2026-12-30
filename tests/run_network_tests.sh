#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-gcc}
flags="-std=c11 -O2 -g -Wall -Wextra -Werror"
if [ "${SANITIZE:-0}" = 1 ]; then
    flags="$flags -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie"
    # Hosted sandboxes may disallow the process inspection used by LSan.
    # Preserve caller settings while keeping ASan/UBSan enabled by default.
    export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:halt_on_error=1}"
    export UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}"
fi
cd "$root"
# The flags are intentionally split into compiler arguments.
$cc $flags -Ikernel/include tests/host_network_test.c kernel/net/*.c -o "$tmp/network"
$cc $flags -DKILONS_E1000_TEST -Ikernel/include tests/host_e1000_test.c kernel/devices/e1000.c -o "$tmp/e1000"
"$tmp/network"
"$tmp/e1000"
