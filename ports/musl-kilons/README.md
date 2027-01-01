# musl on kilons (AMD64)

The C library is built from the bundled musl 1.2.5 sources in `vendor/musl`.
Its copyright and license notices are in `vendor/musl/COPYRIGHT`. The
upstream release archive SHA-256 is
`a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4`.

## Build

Run `make clean && make -j4 check-core`. The build invokes the upstream musl
Makefile in `build/musl`, then combines its static archive with the kilons
port objects and GCC's complex arithmetic helpers in `build/libc.a`.
`build/crt0.o` is the native executable entry point. The exported sysroot is
created by `make sysroot`. To exercise the runtime inside QEMU, run
`make check-musl-guest` and `make check-core-guest`.

## ABI boundary

The kernel uses the native kilons AMD64 ABI and `int 0x80`. It does not
implement the Linux binary or syscall ABI. The port translates musl's
internal syscall vocabulary in `src/syscall.c`, including native stat,
directory, signal, terminal, process and socket interfaces. The native
`syscall()` interface uses kilons numbers and native argument layouts.
Use the POSIX functions for portable application code.

Thread creation, TLS, futex waits, cancellation, robust mutex cleanup and
signal return are connected to native kernel operations. The executable
entry point and initial TLS information are supplied by kilons. Terminal
settings are translated field by field. DNS, shared-memory paths and
several platform extensions use native facilities. Unsupported operations
return an error, generally ENOSYS or ENOTSUP.

The bundled musl sources contain platform changes. Compare against the
published 1.2.5 release before updating them. The kilons-specific code is
under `ports/musl-kilons` and native ABI definitions remain in the kernel
and sysroot headers.

The native AMD64 ELF loader supports startup dependencies, versioned
symbols and initial TLS modules. The runtime plugin loader supports
versioned symbols, per-thread dynamic TLS and eager relocation. Its
per-object mapping limit is 32 MiB. Packed RELR relocations are supported. Lazy PLT binding and IFUNC are not supported. Linux executables and Linux system
calls are outside the ABI contract.

The build also produces libc.so and ld-kilons.so.1. The kernel maps and
eagerly relocates the startup dependency graph, then the interpreter enters
the executable through AT_ENTRY. See RELEASE-0.6.42.md for verified behavior
and remaining compiler and POSIX audit limitations.
