#!/usr/bin/env python3
"""Compile static C and C++ programs for kilons with a GNU-compatible compiler."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
from kilons_version import release_version

def main(args):
    root = Path(__file__).resolve().parents[1]
    sysroot = Path(os.environ.get("KILONS_SYSROOT", root / "build/sysroot")).resolve()
    cxx = "--c++" in args or any(a.endswith((".cpp", ".cc", ".cxx", ".C")) for a in args)
    args = [a for a in args if a != "--c++"]
    cross = root / ("build/gnu-toolchain/bin/x86_64-elf-g++" if cxx else "build/gnu-toolchain/bin/x86_64-elf-gcc")
    default_cc = str(cross) if cross.is_file() else ("g++" if cxx else "gcc")
    compiler = shlex.split(os.environ.get("KILONS_HOST_CC", default_cc))
    if not compiler:
        raise SystemExit("kilons-cc: empty KILONS_HOST_CC")
    if args == ["--help"]:
        print("usage: kilons-cc [gcc options] files\n"
              "Build static kilons C/C++ programs. Use --c++ for object-only C++ links.\n"
              "KILONS_SYSROOT and KILONS_HOST_CC override defaults.")
        return 0
    if not args:
        print("kilons-cc: no input files", file=sys.stderr)
        return 1
    if args == ["--version"]:
        print(f"kilons-cc {release_version()} (compiler adapter)", flush=True)
        return subprocess.call(compiler + ["--version"])
    inc = sysroot / "usr/include"
    lib = sysroot / "usr/lib"
    for file in (inc / "stdlib.h", lib / "crt0.o", lib / "libc.a", lib / "libgcc.a", lib / "user.ld"):
        if not file.exists():
            print(f"kilons-cc: missing {file}; run make sysroot first", file=sys.stderr)
            return 1
    try:
        intrinsic = subprocess.check_output(compiler + ["-print-file-name=include"], text=True).strip()
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"kilons-cc: cannot query compiler: {e}", file=sys.stderr)
        return 1
    if not Path(intrinsic).is_dir():
        print("kilons-cc: compiler intrinsic include directory not found", file=sys.stderr)
        return 1
    flags = (["-std=c++20"] if cxx else ["-std=c11"]) + [
             "-ffreestanding", "-fno-stack-protector", "-fno-pie",
             "-m64", "-mno-red-zone", "-mno-avx", "-mno-mmx",
             "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
             "-nostdinc", "-isystem", str(inc), "-isystem", intrinsic]
    if cxx:
        flags = [f for f in flags if f not in ("-ffreestanding", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables")]
        flags += ["-funwind-tables", "-fasynchronous-unwind-tables"]
        cxx_inc = inc / "c++/14"
        if not (cxx_inc / "vector").is_file() or not (lib / "libstdc++.a").is_file() or not (lib / "libgcc_eh.a").is_file():
            print("kilons-cc: missing C++ runtime; run make sysroot first", file=sys.stderr)
            return 1
        # libstdc++'s C compatibility headers use include_next to reach libc.
        i = flags.index("-nostdinc") + 1
        flags[i:i] = ["-isystem", str(cxx_inc / "x86_64-kilons"), "-isystem", str(cxx_inc)]
    compile_only = any(a in ("-c", "-S", "-E", "-M", "-MM", "-fsyntax-only") for a in args)
    if compile_only:
        command = compiler + flags + args
    else:
        command = compiler + flags + ["-nostdlib", "-static", "-no-pie",
            "-Wl,--gc-sections,--build-id=none,-nostdlib,-z,noexecstack", "-Wl,-T," + str(lib / "user.ld"),
            "-L" + str(lib), str(lib / "crt0.o")] + args + (
            ["-Wl,--eh-frame-hdr,--start-group", str(lib / "libstdc++.a"), str(lib / "libc.a"), str(lib / "libgcc.a"), str(lib / "libgcc_eh.a"), "-Wl,--end-group"] if cxx else [str(lib / "libc.a"), str(lib / "libgcc.a")])
    try:
        return subprocess.call(command)
    except OSError as e:
        print(f"kilons-cc: {e}", file=sys.stderr)
        return 1

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
