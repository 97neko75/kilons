# Tiny C Compiler for kilons

Based on TinyCC 0.9.27 from https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27.tar.bz2.
Archive SHA-256 de23af78fca90ce32dff2dd45b3432b2334740bb9bb7b05bf60fdbfc396ceb9c.
See COPYING, RELICENSING and per-file notices for licensing.

The native AMD64 compiler emits static executables, dynamically linked
executables and shared objects for the kilons ABI. The kernel handles the
initial ELF dependency graph and the native runtime provides dlopen.
The compiler can build its own source into second and third stages. The
bootstrap uses the installed GCC runtime archive.

`make check-tcc-asm` exercises AMD64 floating point assembly constraints.
`make check-tcc-kernel` checks the freestanding kernel C build. Assembly
and linking for that build use host GNU tools. The diagnostic ISO can run
`tccdyncheck` and `tccselfcheck`.

`make audit-tcc-musl` compiles each musl C translation unit using host
TinyCC and writes a CSV. `make check-tcc-musl` also fails if any unit fails.
The v0.6.42 audit reports 1247 of 1315 compiled. Complete C99 complex
semantics and AMD64 complex ABI support remain necessary for a complete
TinyCC-built musl. Full musl linking and self-bootstrap are unverified.
This port does not include a C++ compiler.
