# Portage on kilons

The native integration builds upstream Portage 3.0.67, CPython 3.13.5,
Bash and the included GNU command-line tools for the kilons AMD64 ABI.
Sources and checksums are bundled. The target uses musl and the native
kilons syscall interface. The included repository is a small local
repository with two versions of a source package and a base dependency.

## Build and test

Set `QT_HOST_PATH` only if also building QtDBus. The native Xwayland
dependency requires Meson, Ninja, pkg-config, Python, bison and flex.
The Portage cross build requires the usual GNU build tools and a host
Python 3.13 (`KILONS_BUILD_PYTHON` can override its executable).
Python 3.12 or newer is needed by the source extraction scripts.

```bash
make -j4 NATIVE_PORTAGE=1 NATIVE_JOBS=4 iso
make check-native-portage-guest
make check-portage  # separate host-side resolver test
```

The guest test is intended to boot a writable RAM overlay in QEMU and use root via
the configured local sudo policy. It exercises Python imports, ownership,
dependency resolution, a dependency install, source compilation, and an
upgrade. It records serial output under `build/portage-*.log`.
The overlay is volatile and is discarded on reboot. Use a writable installed
root for persistent changes.

For manual use, boot the writable RAM entry or an installed writable root,
then run as root

```sh
emerge --pretend app-misc/kilons-hello
emerge --oneshot =app-misc/kilons-hello-0.6.48
emerge --oneshot =app-misc/kilons-hello-0.6.48-r1
```

The profile uses `/bin/tcc` for C builds. Portage sandboxing and
strip/splitdebug are disabled in the provided profile. The local repository
does not provide the full Gentoo tree, online synchronization, a complete
C++ compiler, or general Gentoo package compatibility.

Validation status for v0.6.48-a: the previous guest run failed on a file
ownership syscall. The syscall mapping has been changed, but the install
and upgrade guest test has not yet been rerun successfully. Run
`make check-native-portage-guest` to verify it on the target.
