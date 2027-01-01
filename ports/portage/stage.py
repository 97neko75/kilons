#!/usr/bin/env python3
"""Assemble a target-only Portage runtime from cross-compiled artifacts."""
import argparse
from pathlib import Path
import os
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]

def main():
    ap = argparse.ArgumentParser()
    for name in ("objects", "sources", "stage"):
        ap.add_argument("--" + name, type=Path, required=True)
    a = ap.parse_args()
    obj, src, stage = (getattr(a, n).resolve() for n in ("objects", "sources", "stage"))
    if stage.exists(): shutil.rmtree(stage)
    stage.mkdir(parents=True)
    def copy(source, dest, executable=False):
        target = stage / dest.lstrip("/")
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        target.chmod(0o755 if executable else 0o644)
        return target
    def link(dest, target):
        p = stage / dest.lstrip("/")
        p.parent.mkdir(parents=True, exist_ok=True)
        p.symlink_to(target)
    binaries = {
        "/usr/bin/python3.13": "python-native/python", "/bin/bash": "bash/bash",
        "/usr/bin/sed": "tool-sed/sed/sed", "/usr/bin/grep": "tool-grep/src/grep",
        "/usr/bin/gzip": "tool-gzip/gzip", "/usr/bin/tar": "tool-tar/src/tar",
        "/usr/bin/find": "tool-findutils/find/find", "/usr/bin/xargs": "tool-findutils/xargs/xargs",
        "/usr/bin/diff": "tool-diffutils/src/diff", "/usr/bin/cmp": "tool-diffutils/src/cmp",
        "/usr/bin/patch": "tool-patch/src/patch",
        "/usr/bin/make": "tool-make/make", "/usr/bin/awk": "tool-gawk/gawk",
        "/usr/bin/bzip2": "bzip2/bzip2",
    }
    for dest, source in binaries.items():
        p = copy(obj / source, dest, True)
        subprocess.run(["strip", str(p)], check=True)
    for dest, target in (("/usr/bin/bunzip2", "bzip2"), ("/usr/bin/bzcat", "bzip2"), ("/usr/bin/python3", "python3.13"), ("/usr/bin/python", "python3"),
                         ("/bin/python3", "/usr/bin/python3"), ("/bin/emerge", "/usr/lib/portage/bin/emerge"),
                         ("/bin/ebuild", "/usr/lib/portage/bin/ebuild"),
                         ("/usr/bin/portageq", "/usr/lib/portage/bin/portageq")):
        link(dest, target)
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc", "test", "tests", "test_*",
                                    "tkinter", "idlelib", "turtledemo", "ensurepip", "config-*")
    python = src / "python/Python-3.13.5"
    shutil.copytree(python / "Lib", stage / "usr/lib/python3.13", ignore=ignore, symlinks=True)
    # CPython's path discovery checks for lib-dynload even with static modules.
    (stage / "usr/lib/python3.13/lib-dynload").mkdir(exist_ok=True)
    pyobj = obj / "python-native"
    config_dir = pyobj / (pyobj / "pybuilddir.txt").read_text().strip()
    for config_file in config_dir.glob("_sysconfigdata_*.py"):
        copy(config_file, "/usr/lib/python3.13/" + config_file.name)
    portage = src / "portage/portage-portage-3.0.67"
    dest = stage / "usr/lib/portage"
    dest.mkdir(parents=True)
    for name in ("bin", "lib"):
        shutil.copytree(portage / name, dest / name, ignore=ignore, symlinks=True)
    # Installed mode reads make.globals from /usr/share/portage/config.
    # Expose the modules through Python's normal site-packages search path.
    for module in ("portage", "_emerge"):
        link("/usr/lib/python3.13/site-packages/" + module,
             "/usr/lib/portage/lib/" + module)
    for p in (dest / "bin").rglob("*"):
        if p.is_file() and not p.is_symlink():
            with p.open("rb") as f: head = f.read(128)
            if head.startswith((b"#!/usr/bin/env python", b"#!/usr/bin/python")):
                data = p.read_bytes()
                p.write_bytes(b"#!/usr/bin/python3\n" + data.split(b"\n", 1)[1])
    config = stage / "usr/share/portage/config"
    config.mkdir(parents=True)
    shutil.copy2(portage / "cnf/make.globals", config)
    shutil.copytree(portage / "cnf/sets", config / "sets")
    shutil.copytree(ROOT / "ports/portage/repo", stage / "var/db/repos/kilons", symlinks=True)
    etc = stage / "etc/portage"
    (etc / "repos.conf").mkdir(parents=True)
    (etc / "make.profile").symlink_to("/var/db/repos/kilons/profiles/kilons")
    (etc / "repos.conf/kilons.conf").write_text(
        "[DEFAULT]\nmain-repo = kilons\n[kilons]\nlocation = /var/db/repos/kilons\n")
    (etc / "make.conf").write_text(
        'ARCH="amd64"\nCHOST="x86_64-kilons"\nACCEPT_KEYWORDS="amd64"\n'
        'FEATURES="-sandbox -usersandbox -strip -splitdebug"\n'
        'CC="/bin/tcc"\nBINPKG_COMPRESS="gzip"\n')
    (etc / "categories").write_text("app-misc\nsys-libs\n")
    for source, dest in ((python / "LICENSE", "/usr/share/licenses/python/LICENSE"),
                         (portage / "COPYING", "/usr/share/licenses/portage/COPYING")):
        copy(source, dest)
    for name, directory in (("bash", "bash-5.2.37"), ("sed", "sed-4.9"), ("grep", "grep-3.11"),
                            ("gzip", "gzip-1.13"), ("tar", "tar-1.35+dfsg"),
                            ("findutils", "findutils-4.10.0"), ("diffutils", "diffutils-3.10"),
                            ("patch", "patch-2.8"), ("bzip2", "bzip2-1.0.8"), ("make", "make-4.4.1"),
                            ("gawk", "gawk-5.2.1")):
        copy(src / directory / ("LICENSE" if name == "bzip2" else "COPYING"), f"/usr/share/licenses/{name}/COPYING")
    copy(ROOT / "ports/portage/guest-smoke.sh", "/usr/share/kilons/portage-smoke.sh")
    print("Portage runtime staged:", stage)

if __name__ == "__main__": main()
