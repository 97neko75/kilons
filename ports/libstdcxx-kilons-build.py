#!/usr/bin/env python3
"""Build the configured GCC 14 libstdc++ translation units for kilons."""
import argparse, concurrent.futures, os, re, shlex, subprocess, sys
from pathlib import Path
import json

def run(command):
    subprocess.run(command, check=True)

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--build",required=True)
    p.add_argument("--cc",default="gcc")
    p.add_argument("--cxx",default="g++")
    p.add_argument("--ar",default="ar")
    p.add_argument("--jobs",type=int,default=6)
    a=p.parse_args()
    root=Path(__file__).resolve().parents[1]
    v=root/"vendor/libstdcxx-kilons"
    out=Path(a.build).resolve()/"libstdcxx"
    out.mkdir(parents=True,exist_ok=True)
    intrinsic=subprocess.check_output(shlex.split(a.cxx)+["-print-file-name=include"],text=True).strip()
    inc=v/"include"
    common=["-O2","-fno-pie","-m64","-mno-red-zone","-mno-avx","-mno-mmx",
            "-ffunction-sections","-fdata-sections","-nostdinc",
            "-isystem",str(root/"system/libc/include"),
            "-isystem",str(root/"ports/musl-kilons/include"),"-isystem",intrinsic]
    cxxinc=["-I"+str(inc/"x86_64-kilons"),"-I"+str(inc),"-I"+str(v/"libsupc++"),"-I"+str(v/"libgcc"),"-I"+str(inc/"backward")]
    units=json.loads((v/"units.json").read_text())
    headers=[p for d in [inc,v/"libsupc++",v/"config",root/"system/libc/include",
                         root/"ports/musl-kilons/include",v/"libiberty"]
             for p in d.rglob("*") if p.is_file() and p.suffix in (".h",".tcc",".def","")]
    newest=max(p.stat().st_mtime_ns for p in headers+[Path(__file__).resolve(), v/"units.json"])
    def build(u):
        src=v/u["source"]; obj=out/(u["id"]+".o")
        if obj.exists() and obj.stat().st_mtime_ns>=max(newest,src.stat().st_mtime_ns):
            return obj
        if u["lang"]=="c":
            cmd=shlex.split(a.cc)+common+["-DHAVE_CONFIG_H","-DIN_GLIBCPP_V3",
                    "-I"+str(v/"libiberty"),"-Wno-error","-c",str(src),"-o",str(obj)]
        else:
            flags=u["flags"]
            # libsupc++ uses C++11 and newer language features even in files
            # stored in the historical c++98 source directory.
            # memory_resource uses a member-template specialization on a private
            # _BigBlock type that has no separate explicit instantiation unit.
            implicit = [] if u["id"] == "memory_resource" else ["-fno-implicit-templates"]
            if u["source"].startswith("libsupc++/"):
                flags=[f for f in flags if not f.startswith("-std=")]+["-std=gnu++20"]
            cmd=shlex.split(a.cxx)+common+cxxinc+implicit+["-D_PTHREADS"]+flags
            if u["ios"]:
                # Upstream rewrites the RTTI reference for dual-ABI ios::failure.
                asm=obj.with_suffix(".s")
                run(cmd+["-gno-as-loc-support","-S",str(src),"-o",str(asm)])
                data=asm.read_text()
                data=re.sub(r"(^_*_ZTISt13__ios_failure:.*?_ZTVN10__cxxabiv120__si_class_type_infoE)",
                            lambda m:m.group(0).replace("_ZTVN10__cxxabiv120__si_class_type_infoE","_ZTVSt19__iosfail_type_info"),
                            data,flags=re.M|re.S)
                asm.write_text(data)
                run(shlex.split(a.cxx)+["-m64","-c",str(asm),"-o",str(obj)])
                return obj
            cmd+=["-c",str(src),"-o",str(obj)]
        run(cmd)
        return obj
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1,min(a.jobs,12))) as pool:
            objects=list(pool.map(build,units))
        archive=out/"libstdc++.a"
        if not archive.exists() or any(o.stat().st_mtime_ns>archive.stat().st_mtime_ns for o in objects):
            tmp=out/"libstdc++.tmp.a"
            tmp.unlink(missing_ok=True)
            run(shlex.split(a.ar)+["rcs",str(tmp)]+[str(o) for o in objects])
            tmp.replace(archive)
        print("kilons libstdc++: %d translation units" % len(objects))
    except subprocess.CalledProcessError as e:
        return e.returncode or 1
    return 0
if __name__=="__main__": sys.exit(main())
