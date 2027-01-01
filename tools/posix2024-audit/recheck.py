#!/usr/bin/env python3
"""Recheck the recorded interface list against a built kilons sysroot."""
import argparse
import collections
import csv
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import tempfile

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("sysroot", type=Path, help="kilons build/sysroot")
p.add_argument("gcc", help="path to x86_64-elf-gcc")
p.add_argument("--output", type=Path, default=Path("rechecked.csv"))
p.add_argument("-j", type=int, default=8)
a = p.parse_args()
root = a.sysroot.resolve() / "usr"
gcc = str(Path(a.gcc).resolve())
inc = subprocess.check_output([gcc, "-print-file-name=include"], text=True).strip()
flags = [gcc, "-std=c17", "-O0", "-ffreestanding", "-fno-builtin",
         "-fno-stack-protector", "-nostdinc", "-D_POSIX_C_SOURCE=202405L",
         "-isystem", str(root / "include"), "-isystem", inc, "-x", "c"]
link = [gcc, "-nostdlib", "-static", "-no-pie", "-Wl,--gc-sections,--build-id=none",
        "-Wl,-T," + str(root / "lib/user.ld"), str(root / "lib/crt0.o")]
with Path(__file__).with_name("interfaces.csv").open(newline="") as f:
    rows = list(csv.DictReader(f))

def check(row):
    if row["group"] not in ("BASE", "OPTIONAL"):
        return "EXCLUDED"
    name = row["name"]
    headers = "".join("#include <" + h + ">\n" for h in row["headers"].split())
    # XSI entries must be checked in the XSI namespace. Testing them with
    # _POSIX_C_SOURCE alone incorrectly reports conforming declarations absent.
    row_flags = flags if "XSI" not in row["codes"].split() else [
        "-D_XOPEN_SOURCE=800" if f == "-D_POSIX_C_SOURCE=202405L" else f
        for f in flags
    ]
    pre = subprocess.run(row_flags + ["-dM", "-E", "-"], input=headers, text=True, capture_output=True)
    if pre.returncode:
        return "HEADER_ERROR"
    if re.search(r"^#define " + re.escape(name) + r"\(", pre.stdout, re.M):
        test = headers + "#ifndef " + name + "\n#error missing\n#endif\n"
        result = subprocess.run(row_flags + ["-fsyntax-only", "-"], input=test, text=True, capture_output=True)
        return "MACRO_PRESENT" if result.returncode == 0 else "MACRO_ERROR"
    source = headers + ("int main(void){ __typeof__(&" + name +
                        ") volatile p = &" + name + "; return p == 0; }\n")
    with tempfile.TemporaryDirectory(prefix="kilons-posix-") as td:
        obj = str(Path(td) / "probe.o")
        exe = str(Path(td) / "probe")
        c = subprocess.run(row_flags + ["-c", "-o", obj, "-"], input=source, text=True, capture_output=True)
        if c.returncode:
            return "NO_DECLARATION"
        l = subprocess.run(link + [obj, str(root / "lib/libc.a"), "-lgcc", "-o", exe],
                           text=True, capture_output=True)
        return "DECL_LINK_FAIL" if l.returncode else "DECL_AND_LINK"

with ThreadPoolExecutor(max_workers=a.j) as pool:
    for row, status in zip(rows, pool.map(check, rows)):
        row["recheck_status"] = status
with a.output.open("w", newline="") as f:
    w = csv.DictWriter(f, fieldnames=list(rows[0]))
    w.writeheader()
    w.writerows(rows)
for group in ("BASE", "OPTIONAL", "OB", "REMOVED", "NONCALL"):
    print(group, dict(collections.Counter(r["recheck_status"] for r in rows if r["group"] == group)))
