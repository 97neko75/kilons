#!/usr/bin/env bash
# Build a freestanding GNU cross toolchain for AMD64 kilons.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cache=${KILONS_GNU_CACHE:-"$root/build/gnu-cache"}
work=${KILONS_GNU_WORK:-"$root/build/gnu-work"}
sources=${KILONS_GNU_SOURCE_DIR:-"$work/src"}
prefix=${KILONS_GNU_PREFIX:-"$root/build/gnu-toolchain"}
sysroot=${KILONS_SYSROOT:-"$root/build/sysroot"}
jobs=${JOBS:-2}
target=x86_64-elf
mkdir -p "$cache" "$work" "$sources" "$prefix"

fetch() {
    local file=$1 url=$2 hash=$3
    if [ ! -f "$cache/$file" ]; then
        echo "Downloading $file"
        curl --fail --location --retry 3 --output "$cache/$file.part" "$url"
        mv "$cache/$file.part" "$cache/$file"
    fi
    printf '%s  %s\n' "$hash" "$cache/$file" | sha512sum --check --status ||
        { echo "Checksum mismatch: $cache/$file" >&2; exit 1; }
}
fetch gcc-14.2.0.tar.xz https://gcc.gnu.org/pub/gcc/releases/gcc-14.2.0/gcc-14.2.0.tar.xz 932bdef0cda94bacedf452ab17f103c0cb511ff2cec55e9112fc0328cbf1d803b42595728ea7b200e0a057c03e85626f937012e49a7515bc5dd256b2bf4bc396
fetch binutils-2.43.tar.xz https://sourceware.org/pub/binutils/releases/binutils-2.43.tar.xz 93e063163e54d6a6ee2bd48dc754270bf757a3635b49a702ed6b310e929e94063958512d191e66beaf44275f7ea60865dbde138b624626739679fcc306b133bb
fetch gmp-6.2.1.tar.bz2 https://gcc.gnu.org/pub/gcc/infrastructure/gmp-6.2.1.tar.bz2 8904334a3bcc5c896ececabc75cda9dec642e401fb5397c4992c4fabea5e962c9ce8bd44e8e4233c34e55c8010cc28db0545f5f750cbdbb5f00af538dc763be9
fetch mpfr-4.1.0.tar.bz2 https://gcc.gnu.org/pub/gcc/infrastructure/mpfr-4.1.0.tar.bz2 410208ee0d48474c1c10d3d4a59decd2dfa187064183b09358ec4c4666e34d74383128436b404123b831e585d81a9176b24c7ced9d913967c5fce35d4040a0b4
fetch mpc-1.2.1.tar.gz https://gcc.gnu.org/pub/gcc/infrastructure/mpc-1.2.1.tar.gz 3279f813ab37f47fdcc800e4ac5f306417d07f539593ca715876e43e04896e1d5bceccfb288ef2908a3f24b760747d0dbd0392a24b9b341bc3e12082e5c836ee
for pair in gcc-14.2.0:tar.xz binutils-2.43:tar.xz gmp-6.2.1:tar.bz2 mpfr-4.1.0:tar.bz2 mpc-1.2.1:tar.gz; do
    name=${pair%:*}
    if [ ! -d "$sources/$name" ]; then
        tar -xf "$cache/$name.${pair#*:}" -C "$sources"
    fi
done
for name in gmp-6.2.1 mpfr-4.1.0 mpc-1.2.1; do
    dep=${name%%-*}
    if [ ! -e "$sources/gcc-14.2.0/$dep" ]; then
        ln -s "../$name" "$sources/gcc-14.2.0/$dep"
    fi
done
export PATH="$prefix/bin:$PATH"
# Release tarballs include generated manuals. Skip regenerating them.
export MAKEINFO=${MAKEINFO:-true}
export CFLAGS="${CFLAGS:--O2 -g0}" CXXFLAGS="${CXXFLAGS:--O2 -g0}"
mkdir -p "$work/binutils-build" "$work/gcc-build"
if [ ! -f "$work/binutils-build/Makefile" ]; then
    (cd "$work/binutils-build" && "$sources/binutils-2.43/configure" \
        --target="$target" --prefix="$prefix" --with-sysroot="$sysroot" \
        --disable-nls --disable-werror --disable-gdb --disable-gprofng --disable-sim)
fi
make -C "$work/binutils-build" -j"$jobs" MAKEINFO=true all-binutils all-gas all-ld
make -C "$work/binutils-build" MAKEINFO=true install-binutils install-gas install-ld
if [ ! -f "$work/gcc-build/Makefile" ]; then
    (cd "$work/gcc-build" && "$sources/gcc-14.2.0/configure" \
        --target="$target" --prefix="$prefix" --with-sysroot="$sysroot" \
        --enable-languages=c,c++ --without-headers --without-isl \
        --disable-multilib --disable-nls --disable-shared --disable-threads \
        --disable-libsanitizer --disable-libssp --disable-libquadmath \
        --disable-libgomp --disable-libatomic --disable-libstdcxx-pch)
fi
make -C "$work/gcc-build" -j"$jobs" MAKEINFO=true all-gcc all-target-libgcc
make -C "$work/gcc-build" MAKEINFO=true install-gcc install-target-libgcc
"$prefix/bin/$target-gcc" --version
echo "GNU cross tools installed in $prefix/bin"
