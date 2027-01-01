#!/usr/bin/env python3
"""Cross-build the native Python, Bash and tools used by Portage, offline."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SOURCES = {
    "python3.13_3.13.5.orig.tar.xz": "Python-3.13.5",
    "bash_5.2.37.orig.tar.xz": "bash-5.2.37",
    "sed_4.9.orig.tar.xz": "sed-4.9",
    "grep_3.11.orig.tar.xz": "grep-3.11",
    "gzip_1.13.orig.tar.xz": "gzip-1.13",
    "tar_1.35+dfsg.orig.tar.xz": "tar-1.35+dfsg",
    "findutils_4.10.0.orig.tar.xz": "findutils-4.10.0",
    "diffutils_3.10.orig.tar.xz": "diffutils-3.10",
    "patch_2.8.orig.tar.xz": "patch-2.8",
    "make-dfsg_4.4.1.orig.tar.xz": "make-4.4.1",
    "gawk_5.2.1.orig.tar.xz": "gawk-5.2.1",
    "bzip2_1.0.8.orig.tar.gz": "bzip2-1.0.8",
}
TOOLS = ("sed", "grep", "gzip", "tar", "findutils", "diffutils", "patch", "make", "gawk")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", type=Path, default=ROOT / "build/native-portage")
    ap.add_argument("--deps", type=Path, default=ROOT / "build/native-xwayland/prefix")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    base, deps = a.build.resolve(), a.deps.resolve()
    src, obj = base / "src", base / "obj"
    src.mkdir(parents=True, exist_ok=True)
    obj.mkdir(parents=True, exist_ok=True)
    sums = {name: digest for digest, name in
            (line.split() for line in (HERE / "dist/SHA256SUMS").read_text().splitlines())}
    for name, root in SOURCES.items():
        archive = HERE / "dist" / name
        with archive.open("rb") as f:
            if hashlib.file_digest(f, "sha256").hexdigest() != sums[name]:
                raise SystemExit("Checksum mismatch: " + name)
        if not (src / root).exists():
            with tarfile.open(archive) as t:
                t.extractall(src, filter="data")
    portage = src / "portage/portage-portage-3.0.67"
    if not portage.exists():
        archive = ROOT / "vendor/portage/portage-3.0.67.tar.gz"
        if hashlib.sha256(archive.read_bytes()).hexdigest() != "3c4f4de6bd84aed11ad249bc4c3cf7806952eb66f86f39b4d634a37eb2b6ff00":
            raise SystemExit("Portage checksum mismatch")
        portage.parent.mkdir(exist_ok=True)
        with tarfile.open(archive) as t:
            t.extractall(portage.parent, filter="data")
    env = os.environ.copy()
    env.update(KILONS_SDK=str(ROOT / "build/sysroot"), KILONS_DEPS_PREFIX=str(deps),
               CC=str(ROOT / "ports/qt6/toolchain/kilons-gcc"),
               CXX=str(ROOT / "ports/qt6/toolchain/kilons-g++"),
               CPPFLAGS="-I" + str(deps / "include"), LDFLAGS="-L" + str(deps / "lib"),
               CFLAGS="-O1 -D_GNU_SOURCE -fcommon",
               ac_cv_func_malloc_0_nonnull="yes", ac_cv_func_realloc_0_nonnull="yes",
               ac_cv_buggy_getaddrinfo="no", ac_cv_file__dev_ptmx="yes", ac_cv_file__dev_ptc="no",
               ac_cv_broken_sem_getvalue="yes")
    env["PKG_CONFIG_LIBDIR"] = str(deps / "lib/pkgconfig")
    def run(command, cwd, environment):
        print("+", " ".join(map(str, command)), flush=True)
        subprocess.run(list(map(str, command)), cwd=cwd, env=environment, check=True)
    # Debian's dfsg tarball omits the manual source and its configure
    # template. The native package only needs the make executable.
    doc_template = src / "make-4.4.1/doc/Makefile.in"
    if not doc_template.exists():
        doc_template.parent.mkdir(parents=True, exist_ok=True)
        doc_template.write_text("# Documentation omitted from the build.\n")
    def configure(name, tree, options, e):
        d = obj / name
        d.mkdir(exist_ok=True)
        if not (d / "config.status").exists():
            run([src / tree / "configure", "--build=x86_64-linux-gnu",
                 "--host=x86_64-linux-musl", "--prefix=/usr", *options], d, e)
        return d
    def make(d, e, *targets):
        # Some gnulib configure probes emit target typedefs into this make
        # variable on cross builds. Override only in the affected projects.
        flags = ["GL_CFLAG_GNULIB_WARNINGS="] if d.name in ("tool-tar", "tool-findutils", "tool-make") or d.parent.name == "tool-make" else []
        run(["make", "-j" + str(max(1, a.jobs)), *flags, *targets], d, e)
    p = configure("python-native", "Python-3.13.5",
                  ["--with-build-python=" + os.environ.get("KILONS_BUILD_PYTHON", "python3.13"),
                   "--without-ensurepip", "--disable-test-modules", "--without-readline", "--disable-shared"], env)
    setup = p / "Modules/Setup.local"
    if not (p / ".built").exists() or not setup.exists() or setup.read_bytes() != (HERE / "python-setup.local").read_bytes():
        shutil.copy2(HERE / "python-setup.local", setup)
        make(p, env, "python", "pybuilddir.txt")
        (p / ".built").touch()
    bash = configure("bash", "bash-5.2.37",
                     ["--without-bash-malloc", "--disable-nls", "--disable-readline", "--disable-history"], env)
    if not (bash / ".built").exists():
        make(bash, env)
        (bash / ".built").touch()
    e = env.copy()
    for name, tree in zip(TOOLS, list(SOURCES.values())[2:2+len(TOOLS)]):
        e["CFLAGS"] = "-O1 -D_GNU_SOURCE -fcommon" + (" -include stdbool.h" if name in ("diffutils", "patch", "gawk") else " -include stdbool.h -include sys/types.h" if name == "make" else "")
        d = configure("tool-" + name, tree,
                      ["--disable-nls", "--without-gmp", "--without-readline", "--disable-extensions"], e)
        if (d / ".built").exists():
            continue
        if name == "make":
            # The Debian source archive omits generated man pages. Only the program is needed.
            if not (d / "src/config.h").exists():
                run(["./config.status", "src/config.h"], d, e)
            # 'all' first generates gnulib's replacement headers.
            make(d / "lib", e, "all")
            make(d, e, "make")
        elif name == "gawk":
            # The target libc supplies getopt. Do not link the duplicate GNU copy.
            make(d / "support", e, "libsupport.a")
            run(["ar", "d", "libsupport.a", "getopt.o", "getopt1.o"], d / "support", e)
            make(d, e, "gawk")
        else:
            if name == "findutils":
                e["CPPFLAGS"] = "-I" + str(deps / "include")
                e["CFLAGS"] = "-O1 -D_GNU_SOURCE -fcommon -include stdbool.h -include sys/types.h"
            make(d, e)
        (d / ".built").touch()
    # bzip2 uses a makefile in its source directory. Copy it so a failed
    # cross-build never contaminates the verified source tree.
    bz = obj / "bzip2"
    if not (bz / ".built").exists():
        if bz.exists(): shutil.rmtree(bz)
        shutil.copytree(src / "bzip2-1.0.8", bz)
        run(["make", "-j" + str(max(1, a.jobs)), "CC=" + env["CC"],
             "CFLAGS=-O1 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64", "bzip2"], bz, env)
        (bz / ".built").touch()
    # Stage expects sources under these two namespaces.
    (src / "python").mkdir(exist_ok=True)
    if not (src / "python/Python-3.13.5").exists():
        (src / "python/Python-3.13.5").symlink_to("../Python-3.13.5", target_is_directory=True)
    run(["python3", HERE / "stage.py", "--objects", obj, "--sources", src,
         "--stage", base / "stage"], ROOT, env)
    (base / ".ready").touch()

if __name__ == "__main__":
    main()
