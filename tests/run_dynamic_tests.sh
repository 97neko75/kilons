#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-gcc}
"$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
    -Wl,--hash-style=both,-soname,libfixture.so -o "$tmp/libfixture.so" tests/dynamic_fixture_lib.c
"$cc" -fPIE -ffreestanding -fno-stack-protector -nostdlib -pie \
    -Wl,--allow-shlib-undefined,-E,--hash-style=both,-e,_start,--dynamic-linker=/lib/ld-kilons.so.1 \
    -o "$tmp/main" tests/dynamic_fixture_main.c -L"$tmp" -lfixture
"$cc" -std=c11 -D_GNU_SOURCE -DKILONS_HOST_TEST -DKILONS_DIAGNOSTIC=0 -O2 \
    -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Ikernel/include \
    tests/host_dynamic_test.c kernel/process/process.c -Wl,--gc-sections -o "$tmp/test"
"$tmp/test" "$tmp" "$tmp/main"
