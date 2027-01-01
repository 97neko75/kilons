#!/usr/bin/env python3
"""GCC driver for the kilons sysroot; no host headers or libraries are linked."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

def main():
    cxx = Path(sys.argv[0]).name.endswith("g++")
    cc = shlex.split(os.environ.get("KILONS_CXX" if cxx else "KILONS_CC", "g++" if cxx else "gcc"))
    args = sys.argv[1:]
    if args in (["--version"], ["-v"], ["-dumpmachine"], ["-dumpversion"]):
        return subprocess.call(cc + args)
    sdk = Path(os.environ.get("KILONS_SDK") or
               Path(__file__).resolve().parents[3] / "build/sysroot").resolve()
    if not (sdk / "usr/lib/libc.a").is_file():
        sys.exit("Set KILONS_SDK to the kilons sysroot")
    inc, lib = sdk / "usr/include", sdk / "usr/lib"
    intrinsic = subprocess.check_output(cc + ["-print-file-name=include"], text=True).strip()
    flags = ["-m64", "-mno-red-zone", 
             "-U__linux__", "-U__linux", "-Ulinux", "-D__kilons__",
             "-nostdinc", "-isystem", str(inc), "-isystem", intrinsic]
    # Qt's OpenGL ES build needs the Khronos declarations before the
    # smaller kilons GLES subset in the sysroot.
    if os.environ.get("KILONS_QT_GL_HEADERS"):
        flags[0:0] = ["-isystem", os.environ["KILONS_QT_GL_HEADERS"]]
    if cxx:
        cxxinc = inc / "c++/14"
        flags[0:0] = ["-isystem", str(cxxinc / "x86_64-kilons"), "-isystem", str(cxxinc)]
    if any(a in ("-c", "-S", "-E", "-M", "-MM", "-fsyntax-only") for a in args):
        return subprocess.call(cc + flags + args)
    if "-shared" in args or "-r" in args:
        return subprocess.call(cc + flags + ["-nostdlib", "-L" + str(lib)] + args)
    # musl provides these libraries in libc. Never search the host for them.
    args = [a for a in args if a not in ("-lm", "-lpthread", "-ldl", "-lrt", "-lutil")]
    libs = [str(lib / "libc.a"), str(lib / "libgcc.a")]
    if cxx:
        libs = [str(lib / "libstdc++.a"), *libs, str(lib / "libgcc_eh.a")]
    if os.environ.get("KILONS_EXTRA_STATIC_LIBS"):
        libs += shlex.split(os.environ["KILONS_EXTRA_STATIC_LIBS"])
    cmd = cc + flags + ["-nostdlib", "-static", "-no-pie",
                         "-Wl,-z,noexecstack,--build-id=none,-T," + str(lib / "user.ld"),
                         str(lib / "crt0.o"), "-L" + str(lib)] + args + [
                             "-Wl,--start-group", *libs, "-Wl,--end-group"]
    return subprocess.call(cmd)

if __name__ == "__main__":
    sys.exit(main())
