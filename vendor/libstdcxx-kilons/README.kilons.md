# GCC 14.2 libstdc++ port

Source origin is the GCC 14.2.0 release, obtained from Debian's
`gcc-14-source` 14.2.0-19 package. Copyright and license notices remain in
the upstream files. GCC runtime components use GPLv3 with the GCC Runtime
Library Exception where stated. The libiberty files retain their individual
GPL/LGPL terms and exceptions. See COPYING3, COPYING.RUNTIME and
libiberty/COPYING and libiberty/COPYING.LIB.

The installed headers under include/x86_64-kilons and the configuration
headers in libiberty are target configuration. units.json lists the source
units and their compilation options. The build script in ports compiles them
against the native kilons musl headers and links with the host toolchain's
AMD64 libgcc and libgcc_eh. This is a static runtime port.
