# Tiny C Compiler for kilons

Based on TinyCC 0.9.27 from https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27.tar.bz2.
Archive SHA-256 de23af78fca90ce32dff2dd45b3432b2334740bb9bb7b05bf60fdbfc396ceb9c.
TinyCC is LGPL 2.1 or later. See COPYING and RELICENSING. The runtime
sources retain their original notices and the linking exception in
lib/libtcc1.c. The port selects static AMD64 output, kilons paths, startup
objects, ELF load addresses, TLS relocations and writable/executable
segment separation. The host toolchain builds the compiler as a native
kilons executable. This port provides a C compiler and static linking.
It does not provide a native C++ compiler or dynamic linking.
