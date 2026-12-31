#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${1:-"$root/build/musl"}
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
cat > "$out/config.mak.tmp" <<CONFIG
srcdir = $root/vendor/musl
ARCH = x86_64
CC = ${CC:-gcc}
AR = ${AR:-ar}
RANLIB = ${RANLIB:-ranlib}
CFLAGS = -O2 -fno-pie -fno-stack-protector -mno-red-zone -mno-avx -mno-mmx -ffunction-sections -fdata-sections
CFLAGS_AUTO =
CONFIG
if ! cmp -s "$out/config.mak.tmp" "$out/config.mak"; then mv "$out/config.mak.tmp" "$out/config.mak"; else rm "$out/config.mak.tmp"; fi
"${MAKE:-make}" -C "$out" -f "$root/vendor/musl/Makefile" lib/libc.a
