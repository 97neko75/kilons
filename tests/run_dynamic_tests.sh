#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${CC:-gcc}
"$cc" -fPIC -shared -nostdlib -Wl,--hash-style=both,-z,max-page-size=0x1000,-e,kilons_interpreter_start \
    -o "$tmp/ld-kilons.so.1" ports/musl-kilons/src/interp_amd64.S
"$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
    -Wl,--hash-style=both,-soname,libfixture.so -o "$tmp/libfixture.so" tests/dynamic_fixture_lib.c
"$cc" -fPIE -ffreestanding -fno-stack-protector -nostdlib -pie \
    -Wl,--allow-shlib-undefined,-E,--hash-style=both,-e,_start,--dynamic-linker=/lib/ld-kilons.so.1 \
    -o "$tmp/main" tests/dynamic_fixture_main.c -L"$tmp" -lfixture
"$cc" -std=c11 -D_GNU_SOURCE -DKILONS_HOST_TEST -DKILONS_DIAGNOSTIC=0 -O2 \
    -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Ikernel/include \
    tests/host_dynamic_test.c kernel/process/process.c -Wl,--gc-sections -o "$tmp/test"
"$tmp/test" "$tmp" "$tmp/main"
# Runtime plugin loader is tested with host libc and real ELF TLS relocations.
"$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
    -Wl,--hash-style=both,--version-script=tests/plugin_tls_versions.map \
    -o "$tmp/libtls.so" tests/plugin_tls.c
"$cc" -D_GNU_SOURCE -DKILONS_LOADER_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror -Wno-nonnull-compare \
    ports/musl-kilons/src/dlfcn.c tests/host_plugin_tls_test.c -pthread -o "$tmp/plugin-test"
set --
for n in $(seq 1 40); do
    cp "$tmp/libtls.so" "$tmp/libtls-$n.so"
    set -- "$@" "$tmp/libtls-$n.so"
done
"$tmp/plugin-test" "$tmp/libtls.so" "$@"
# The executable records a version requirement against the library. The
# kernel loader must resolve it through GNU verneed/verdef/versym tables.
"$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
    -Wl,--hash-style=both,-soname,libfixture.so,--version-script=tests/dynamic_fixture_versions.map \
    -o "$tmp/libfixture.so" tests/dynamic_fixture_lib.c
"$cc" -fPIE -ffreestanding -fno-stack-protector -nostdlib -pie \
    -Wl,--allow-shlib-undefined,-E,--hash-style=both,-e,_start,--dynamic-linker=/lib/ld-kilons.so.1 \
    -o "$tmp/main" tests/dynamic_fixture_main.c -L"$tmp" -lfixture
"$tmp/test" "$tmp" "$tmp/main"
# Exercise actual GNU ld packed relative relocations in both loaders.
if "$cc" -fPIC -Wl,-z,pack-relative-relocs -shared -nostdlib tests/dynamic_fixture_lib.c -o "$tmp/probe.so" >/dev/null 2>&1 &&
   readelf -d "$tmp/probe.so" | grep -q RELR; then
    "$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
        -Wl,-z,pack-relative-relocs,--hash-style=both,-soname,libfixture.so \
        -o "$tmp/libfixture.so" tests/dynamic_fixture_lib.c
    "$cc" -fPIE -ffreestanding -fno-stack-protector -nostdlib -pie \
        -Wl,-z,pack-relative-relocs,--allow-shlib-undefined,-E,--hash-style=both,-e,_start,--dynamic-linker=/lib/ld-kilons.so.1 \
        -o "$tmp/main" tests/dynamic_fixture_main.c -L"$tmp" -lfixture
    REQUIRE_RELR=1 "$tmp/test" "$tmp" "$tmp/main"
    "$cc" -fPIC -ffreestanding -fno-stack-protector -shared -nostdlib \
        -Wl,-z,pack-relative-relocs,--hash-style=both,--version-script=tests/plugin_tls_versions.map \
        -o "$tmp/libpacked.so" tests/plugin_tls.c
    "$tmp/plugin-test" "$tmp/libpacked.so"
else
    echo "SKIP: host linker does not support packed relative relocations"
fi
