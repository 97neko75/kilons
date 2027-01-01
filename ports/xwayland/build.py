#!/usr/bin/env python3
"""Build the pinned, static kilons Xwayland and its X11 client dependencies."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

def run(args, *, cwd, env):
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True)

def unpack(archive, dest):
    with tarfile.open(archive) as tar:
        roots = {m.name.split('/')[0] for m in tar.getmembers() if m.name not in ('', '.')}
        if len(roots) != 1:
            raise ValueError(f"Expected one archive root: {archive}")
        tar.extractall(dest, filter="data")
        return dest / roots.pop()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", type=Path, default=ROOT / "build/native-xwayland")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    base = a.build.resolve()
    src, obj, prefix, stage = (base / n for n in ("src", "obj", "prefix", "stage"))
    for p in (src, obj, prefix, stage):
        p.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(KILONS_SDK=str(ROOT / "build/sysroot"),
               CC=str(ROOT / "ports/qt6/toolchain/kilons-gcc"),
               CXX=str(ROOT / "ports/qt6/toolchain/kilons-g++"),
               CFLAGS="-O2 -D_GNU_SOURCE -fcommon", CXXFLAGS="-O2 -D_GNU_SOURCE",
               CPPFLAGS=f"-I{prefix}/include", LDFLAGS=f"-L{prefix}/lib",
               PKG_CONFIG_LIBDIR=f"{prefix}/lib/pkgconfig:{prefix}/share/pkgconfig",
               PKG_CONFIG_PATH="", xorg_cv_malloc0_returns_null="no",
               XCBPROTO_DIR=str(prefix / "share/xcb"))
    # bison must be able to find m4. A relocated bison may also need BISON_PKGDATADIR.
    env.pop("KILONS_EXTRA_STATIC_LIBS", None)
    manifest = json.loads((HERE / "manifest.json").read_text())
    trees = {}
    for key, entry in manifest.items():
        archive = HERE / "dist" / entry["file"]
        if hashlib.sha256(archive.read_bytes()).hexdigest() != entry["sha256"]:
            raise ValueError(f"Checksum mismatch: {archive}")
        # A fresh tree avoids applying patches twice after an interrupted build.
        with tarfile.open(archive) as t:
            root = t.getmembers()[0].name.split('/')[0]
        tree = src / root
        if not tree.exists():
            tree = unpack(archive, src)
        trees[key] = tree
    for key, patch in (("wayland", "wayland.patch"), ("libxcvt", "libxcvt.patch"),
                       ("xwayland", "xwayland.patch"), ("libxcb", "libxcb.patch")):
        stamp = trees[key] / ".kilons-patched"
        if not stamp.exists():
            run(["patch", "-p1", "--forward", "-i", HERE / "patches" / patch],
                cwd=trees[key], env=env)
            stamp.touch()
    env["PYTHONPATH"] = str(trees["xcb-proto"]) + (":" + env["PYTHONPATH"] if env.get("PYTHONPATH") else "")
    jobs = f"-j{max(1,a.jobs)}"
    def pc(name, version, libs="", cflags=""):
        d = prefix / "lib/pkgconfig"; d.mkdir(parents=True, exist_ok=True)
        (d / (name + ".pc")).write_text(
            f"prefix={prefix}\nlibdir=\u0024{{prefix}}/lib\nincludedir=\u0024{{prefix}}/include\n"
            f"Name: {name}\nDescription: kilons {name}\nVersion: {version}\n"
            f"Libs: -L\u0024{{libdir}} {libs}\nCflags: -I\u0024{{includedir}} {cflags}\n")
    def auto(key, options=(), sub=None):
        d = obj / key; d.mkdir(exist_ok=True)
        if (d / ".installed").exists(): return
        tree = trees[key] / sub if sub else trees[key]
        run([tree / "configure", f"--prefix={prefix}", "--build=x86_64-linux-gnu",
             "--host=x86_64-linux-musl", "--disable-shared", "--enable-static", *options],
            cwd=d, env=env)
        run(["make", jobs], cwd=d, env=env)
        run(["make", "install"], cwd=d, env=env)
        (d / ".installed").touch()
    def meson(key, options=()):
        d = obj / ("meson-" + key)
        if (d / ".installed").exists(): return
        cross = base / "cross.ini"
        cc = ROOT / "ports/qt6/toolchain/kilons-gcc"
        cross.write_text("[binaries]\n" + f"c = {str(cc)!r}\n" +
            "ar = 'ar'\nstrip = 'strip'\npkg-config = 'pkg-config'\n"
            "[host_machine]\nsystem = 'linux'\ncpu_family = 'x86_64'\n"
            "cpu = 'x86_64'\nendian = 'little'\n[properties]\nneeds_exe_wrapper = true\n")
        if not (d / "build.ninja").exists():
            run(["meson", "setup", d, trees[key], "--cross-file", cross,
                 f"--prefix={prefix}", "--libdir=lib", "--default-library=static", *options],
                cwd=base, env=env)
        run(["meson", "compile", "-C", d, jobs], cwd=base, env=env)
        if key != "xwayland":
            run(["meson", "install", "-C", d], cwd=base, env=env)
        (d / ".installed").touch()
    # zlib uses its own configure dialect.
    z = trees["zlib"]; zd = obj / "zlib"; zd.mkdir(exist_ok=True)
    if not (zd / ".installed").exists():
        run([z / "configure", "--static", f"--prefix={prefix}"], cwd=zd, env=env)
        run(["make", jobs], cwd=zd, env=env)
        run(["make", "install"], cwd=zd, env=env); (zd / ".installed").touch()
    inc = prefix / "include"; inc.mkdir(exist_ok=True)
    lib = prefix / "lib"; lib.mkdir(exist_ok=True)
    ffi = trees["libffi"]; fd = obj / "ffi"; fd.mkdir(exist_ok=True)
    shutil.copy(HERE / "config/fficonfig.h", fd / "fficonfig.h")
    header = (ffi / "include/ffi.h.in").read_text()
    for old, new in {"@VERSION@":"3.4.8","@TARGET@":"X86_64",
                     "@HAVE_LONG_DOUBLE@":"1","@FFI_EXEC_TRAMPOLINE_TABLE@":"0"}.items():
        header = header.replace(old, new)
    (inc / "ffi.h").write_text(header)
    shutil.copy(ffi / "src/x86/ffitarget.h", inc)
    def archive(name, sources, flags, directory):
        directory.mkdir(exist_ok=True)
        objects = []
        for i, source in enumerate(sources):
            out = directory / (str(i) + ".o")
            run([env["CC"], "-O2", "-D_GNU_SOURCE", *flags, "-c", source, "-o", out],
                cwd=directory, env=env); objects.append(out)
        target = lib / ("lib" + name + ".a")
        if target.exists(): target.unlink()
        run(["ar", "rcs", target, *objects], cwd=directory, env=env)
    archive("ffi", [ffi / ("src/" + s) for s in
            ("prep_cif.c","types.c","raw_api.c","java_raw_api.c","closures.c",
             "x86/ffi64.c","x86/ffiw64.c","x86/unix64.S","x86/win64.S")],
            [f"-I{fd}",f"-I{ffi}/include",f"-I{ffi}/src/x86",f"-I{inc}"], fd)
    pc("libffi","3.4.8","-lffi")
    archive("md", [ROOT / "vendor/bearssl/src" / x for x in
                   ("hash/sha1.c","codec/dec32be.c","codec/enc32be.c")],
            [f"-I{ROOT}/vendor/bearssl/inc",f"-I{ROOT}/vendor/bearssl/src"],obj / "md")
    shutil.copy(HERE / "config/sha1.h", inc)
    shutil.copy(ROOT / "vendor/bearssl/inc/bearssl_hash.h", inc)
    for key in ("xorgproto","xtrans","xcb-proto","libxau","libxdmcp","libxcb",
                "libx11","libxext","libxfixes","libxdamage","libxrender","libxrandr",
                "libxkbfile","libfontenc","libxfont","libxshmfence"):
        opts = ["--disable-docs","--disable-specs"]
        if key == "libxfont": opts = ["--disable-freetype","--disable-bdfformat","--disable-snfformat","--disable-docs"]
        if key == "libxshmfence": opts = ["--disable-futex","--with-shared-memory-dir=/tmp"]
        auto(key, opts)
    scanner = shutil.which("wayland-scanner")
    if not scanner: raise RuntimeError("Install host wayland-scanner (libwayland-bin)")
    pcdir = prefix / "share/pkgconfig"; pcdir.mkdir(parents=True, exist_ok=True)
    (pcdir / "wayland-scanner.pc").write_text(
        f"wayland_scanner={scanner}\nName: Wayland Scanner\nDescription: Host scanner\nVersion: 1.23.1\n")
    wl = trees["wayland"]; wd = obj / "wayland"; wd.mkdir(exist_ok=True)
    shutil.copy(HERE / "config/wayland-config.h", wl / "config.h")
    for suffix in ("client-header", "client-header-core", "public-code"):
        out = wd / {"client-header":"wayland-client-protocol.h",
                     "client-header-core":"wayland-client-protocol-core.h",
                     "public-code":"wayland-protocol.c"}[suffix]
        args = [scanner, "-s"]
        if suffix == "client-header-core": args += ["-c", "client-header"]
        else: args += [suffix]
        run([*args, wl / "protocol/wayland.xml", out], cwd=wd, env=env)
    (wd / "wayland-version.h").write_text('#define WAYLAND_VERSION "1.23.1"\n#define WAYLAND_VERSION_MAJOR 1\n#define WAYLAND_VERSION_MINOR 23\n#define WAYLAND_VERSION_MICRO 1\n')
    for f in ("wayland-client.h","wayland-client-core.h","wayland-util.h"):
        shutil.copy(wl / "src" / f, inc)
    for f in wd.glob("*.h"): shutil.copy(f, inc)
    archive("wayland-client", [wl / "src" / x for x in
            ("wayland-client.c","connection.c","wayland-os.c","wayland-util.c")] +
            [wd / "wayland-protocol.c"], [f"-I{wd}", f"-I{wl}/src", f"-I{inc}"],obj / "wl-obj")
    pc("wayland-client","1.23.1","-lwayland-client -lffi")
    meson("pixman", ["-Dtests=disabled","-Dgtk=disabled","-Dlibpng=disabled","-Ddemos=disabled"])
    meson("libxkbcommon", ["-Denable-tools=false","-Denable-x11=false","-Denable-wayland=false",
           "-Denable-docs=false","-Denable-xkbregistry=false","-Denable-bash-completion=false",
           "-Dxkb-config-root=/usr/share/X11/xkb","-Dx-locale-root=/usr/share/X11/locale"])
    meson("libxcvt")
    meson("wayland-protocols", ["-Dtests=false"])
    meson("xkeyboard-config", ["-Dnls=false","-Dcompat-rules=false"])
    # X11's static .pc keeps xcb private; xkbcomp needs the full link closure.
    env["KILONS_EXTRA_STATIC_LIBS"] = " ".join(str(lib / x) for x in
        ("libX11.a","libxcb.a","libXau.a","libXdmcp.a"))
    auto("x11-xkb-utils", ["--with-xkb-config-root=/usr/share/X11/xkb"], "xkbcomp")
    env["KILONS_EXTRA_STATIC_LIBS"] = str(lib / "libz.a")
    meson("xwayland", ["-Dglamor=false","-Dglx=false","-Dxdmcp=false","-Dxdm-auth-1=false",
        "-Dsecure-rpc=false","-Dipv6=false","-Dinput_thread=false","-Dxwayland_ei=false",
        "-Dxv=false","-Dxvfb=false","-Ddri3=false","-Ddrm=false","-Dmitshm=false",
        "-Dxselinux=false","-Dsystemd_notify=false","-Dlibdecor=false","-Ddocs=false",
        "-Ddevel-docs=false","-Dsha1=libmd","-Dxkb_dir=/usr/share/X11/xkb",
        "-Dxkb_bin_dir=/bin","-Dxkb_output_dir=/tmp","-Dxwayland-path=/bin"])
    if stage.exists(): shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    for source, name in ((obj / "meson-xwayland/hw/xwayland/Xwayland","Xwayland"),
                         (prefix / "bin/xkbcomp","xkbcomp")):
        shutil.copy(source, stage / "bin" / name)
        run(["strip", stage / "bin" / name], cwd=base, env=env)
    run([env["CC"], f"-I{inc}", HERE / "x11-smoke.c", f"-L{lib}",
         "-lX11", "-lxcb", "-lXau", "-lXdmcp", "-o", stage / "bin/x11-smoke"], cwd=base, env=env)
    run(["strip", stage / "bin/x11-smoke"], cwd=base, env=env)
    data = stage / "usr/share/X11"
    data.mkdir(parents=True)
    shutil.copytree(prefix / "share/X11/xkb", data / "xkb", symlinks=True)
    licenses = stage / "usr/share/licenses/xwayland"; licenses.mkdir(parents=True)
    for key in ("xwayland","xorgproto","xtrans","pixman","libx11","libxau","libxdmcp",
                "libxext","libxfixes","libxdamage","libxrender","libxrandr","libxkbfile",
                "libxfont","libfontenc","libxcb","xcb-proto","libxkbcommon","libxcvt",
                "xkeyboard-config","wayland","wayland-protocols","libffi","zlib","x11-xkb-utils"):
        for name in ("COPYING","LICENSE","COPYRIGHT","COPYING.MIT","README"):
            p = trees[key] / name
            if p.is_file():
                shutil.copy(p, licenses / (key + "-" + name)); break
    shutil.copy(ROOT / "vendor/bearssl/LICENSE.txt", licenses / "bearssl-LICENSE.txt")
    (base / ".ready").touch()
    print(f"Native Xwayland stage: {stage}")

if __name__ == "__main__":
    main()
