#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-gcc}
flags="-std=c11 -O2 -g -Wall -Wextra -Werror"
if [ "${SANITIZE:-0}" = 1 ]; then
    flags="$flags -O1 -fsanitize=address,undefined -fno-omit-frame-pointer"
fi
cd "$root"
$cc $flags -Ikernel/include tests/host_smp_topology_test.c \
    kernel/arch/amd64/madt.c kernel/arch/amd64/smp_topology.c -o "$tmp/smp"
"$tmp/smp"
