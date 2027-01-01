#!/usr/bin/env python3
"""Build target libdbus and dbus-daemon with native expat, from pinned sources."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", type=Path, default=ROOT / "build/native-dbus")
    ap.add_argument("--jobs", type=int, default=4)
    args = ap.parse_args()
    base = args.build.resolve()
    src, prefix, stage = (base / n for n in ("src", "prefix", "stage"))
    for path in (src, prefix):
        path.mkdir(parents=True, exist_ok=True)
    checksums = dict((name, digest) for digest, name in
                     (line.split() for line in (HERE / "dist/SHA256SUMS").read_text().splitlines()))
    for name, directory in (("expat_2.9.0.orig.tar.gz", "libexpat-R_2_9_0"),
                            ("dbus_1.16.2.orig.tar.xz", "dbus-1.16.2")):
        archive = HERE / "dist" / name
        with archive.open("rb") as f:
            if hashlib.file_digest(f, "sha256").hexdigest() != checksums[name]:
                raise SystemExit("Checksum mismatch: " + name)
        if not (src / directory).is_dir():
            with tarfile.open(archive) as tar:
                tar.extractall(src, filter="data")
    env = os.environ.copy()
    cc = ROOT / "ports/qt6/toolchain/kilons-gcc"
    env.update(KILONS_SDK=str(ROOT / "build/sysroot"), CC=str(cc),
               CFLAGS="-O2 -D_GNU_SOURCE", PKG_CONFIG_PATH="",
               PKG_CONFIG_LIBDIR=f"{prefix}/lib/pkgconfig:{prefix}/share/pkgconfig")
    def run(*cmd):
        print("+", *cmd, flush=True)
        subprocess.run(list(map(str, cmd)), env=env, check=True)
    expat = base / "expat-build"
    run("cmake", "-S", src / "libexpat-R_2_9_0/expat", "-B", expat, "-G", "Ninja",
        "-DCMAKE_SYSTEM_NAME=Linux", "-DCMAKE_SYSTEM_PROCESSOR=x86_64",
        f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DCMAKE_INSTALL_LIBDIR=lib", "-DEXPAT_SHARED_LIBS=OFF",
        "-DEXPAT_BUILD_TOOLS=OFF", "-DEXPAT_BUILD_TESTS=OFF",
        "-DEXPAT_BUILD_EXAMPLES=OFF", "-DEXPAT_BUILD_DOCS=OFF",
        "-DEXPAT_BUILD_PKGCONFIG=ON")
    run("cmake", "--build", expat, "--parallel", str(max(1, args.jobs)))
    run("cmake", "--install", expat)
    cross = base / "cross.ini"
    cross.write_text(f"[binaries]\nc = {str(cc)!r}\nar = 'ar'\nstrip = 'strip'\n"
                     "pkg-config = 'pkg-config'\n[host_machine]\nsystem = 'linux'\n"
                     "cpu_family = 'x86_64'\ncpu = 'x86_64'\nendian = 'little'\n"
                     "[properties]\nneeds_exe_wrapper = true\n")
    dbus = base / "dbus-build"
    reconfigure = (dbus / "build.ninja").exists()
    setup = ["meson", "setup"] + (["--reconfigure"] if reconfigure else [])
    run(*setup, dbus, src / "dbus-1.16.2", "--cross-file", cross,
            "--prefix=/usr", "--libdir=lib", "--sysconfdir=/etc", "--localstatedir=/var", "--default-library=static",
            "-Dsystemd=disabled", "-Dselinux=disabled", "-Dapparmor=disabled",
            "-Dlibaudit=disabled", "-Dx11_autolaunch=disabled", "-Depoll=disabled",
            "-Dinotify=disabled", "-Dmodular_tests=disabled", "-Dxml_docs=disabled",
            "-Ddoxygen_docs=disabled", "-Dducktype_docs=disabled", "-Dqt_help=disabled")
    run("meson", "compile", "-C", dbus, "-j", str(max(1, args.jobs)))
    dest = base / "dbus-dest"
    if dest.exists(): shutil.rmtree(dest)
    run("meson", "install", "-C", dbus, "--destdir", dest)
    # The compiled runtime paths are /usr and /etc, never the build prefix.
    # Keep the SDK in the same prefix as expat for downstream cross builds.
    for part in ("include", "lib"):
        shutil.copytree(dest / "usr" / part, prefix / part, dirs_exist_ok=True)
    pc = prefix / "lib/pkgconfig/dbus-1.pc"
    # Qt's imported dbus-1 target treats Cflags extras as preprocessor
    # definitions. pthread is already provided by musl and must not become
    # -D-pthread when consumed by CMake.
    pc.write_text(pc.read_text().replace("prefix=/usr", f"prefix={prefix}")
                  .replace(" -pthread", ""))
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    for name in ("dbus-daemon", "dbus-uuidgen", "dbus-send", "dbus-monitor", "dbus-update-activation-environment"):
        out = stage / "bin" / name
        shutil.copy2(dest / "usr/bin" / name, out)
        subprocess.run(["strip", str(out)], check=True)
    for directory in ("usr/share/dbus-1", "etc/dbus-1"):
        shutil.copytree(dest / directory, stage / directory, dirs_exist_ok=True)
    # Build an actual libdbus client against the target libraries.
    run(cc, "-O2", "-D_GNU_SOURCE",
        "-I" + str(prefix / "include/dbus-1.0"),
        "-I" + str(prefix / "lib/dbus-1.0/include"),
        ROOT / "ports/kde6/dbus-smoke.c", prefix / "lib/libdbus-1.a",
        prefix / "lib/libexpat.a", "-o", stage / "bin/native-dbus-check")
    subprocess.run(["strip", str(stage / "bin/native-dbus-check")], check=True)
    licenses = stage / "usr/share/licenses/dbus"
    licenses.mkdir(parents=True)
    shutil.copy2(src / "dbus-1.16.2/COPYING", licenses / "COPYING")
    shutil.copy2(src / "libexpat-R_2_9_0/expat/COPYING", licenses / "EXPAT-COPYING")
    (stage / "usr/share/kilons").mkdir(parents=True, exist_ok=True)
    shutil.copy2(HERE / "dbus-test.conf", stage / "usr/share/kilons/dbus-test.conf")
    print("Native D-Bus SDK:", prefix, "stage:", stage)


if __name__ == "__main__":
    main()
