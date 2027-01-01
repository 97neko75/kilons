#!/usr/bin/env python3
"""Run real Portage resolution and an isolated, non-merging target build."""
import argparse
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
ARCHIVE = ROOT / "vendor/portage/portage-3.0.67.tar.gz"
SHA256 = "3c4f4de6bd84aed11ad249bc4c3cf7806952eb66f86f39b4d634a37eb2b6ff00"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sysroot", type=Path, default=ROOT / "build/sysroot")
    args = ap.parse_args()
    sdk = args.sysroot.resolve()
    if not (sdk / "usr/lib/libc.a").is_file():
        ap.error("run make sysroot first")
    if hashlib.sha256(ARCHIVE.read_bytes()).hexdigest() != SHA256:
        raise SystemExit("Portage archive checksum mismatch")
    repo = ROOT / "ports/portage/repo"
    with tempfile.TemporaryDirectory(prefix="kilons-portage-") as temp:
        tmp = Path(temp)
        with tarfile.open(ARCHIVE) as archive:
            archive.extractall(tmp, filter="data")
        portage = tmp / "portage-portage-3.0.67"
        config = tmp / "root/etc/portage"
        config.mkdir(parents=True)
        (config / "make.profile").symlink_to(repo / "profiles/kilons")
        (config / "repos.conf").mkdir()
        (config / "repos.conf/kilons.conf").write_text(
            f"[DEFAULT]\nmain-repo = kilons\n[kilons]\nlocation = {repo}\n")
        (config / "categories").write_text("app-misc\nsys-libs\n")
        wrapper = tmp / "kilons-cc"
        wrapper.write_text("#!/bin/sh\nexec env KILONS_SYSROOT=" + shlex.quote(str(sdk))
            + " KILONS_HOST_CC=" + shlex.quote(os.environ.get("KILONS_HOST_CC", "gcc"))
            + " python3 " + shlex.quote(str(ROOT / "tools/kilons-cc.py")) + ' "$@"\n')
        wrapper.chmod(0o755)
        (config / "make.conf").write_text(
            'ACCEPT_KEYWORDS="amd64"\nFEATURES="-sandbox -usersandbox -strip -splitdebug"\n'
            f'CC="{wrapper}"\n')
        (tmp / "tmp").mkdir()
        (tmp / "distfiles").mkdir()
        env = os.environ.copy()
        env.update(PORTAGE_CONFIGROOT=str(tmp / "root"), PORTAGE_TMPDIR=str(tmp / "tmp"),
            DISTDIR=str(tmp / "distfiles"), PYTHONDONTWRITEBYTECODE="1")
        # Only pretend and image installation are used. No merge into the host.
        result = subprocess.run([str(portage / "bin/emerge"), "--pretend", "--verbose",
                                 "app-misc/kilons-hello"], env=env, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=True)
        print(result.stdout, end="")
        for atom in ("sys-libs/kilons-base", "app-misc/kilons-hello"):
            if atom not in result.stdout:
                raise SystemExit("Missing dependency in Portage resolution: " + atom)
        for ebuild in (repo / "sys-libs/kilons-base/kilons-base-0.6.48.ebuild",
                       repo / "app-misc/kilons-hello/kilons-hello-0.6.48.ebuild"):
            subprocess.run([str(portage / "bin/ebuild"), str(ebuild),
                            "clean", "compile", "install"], env=env, check=True)
        image = tmp / "tmp/portage/app-misc/kilons-hello-0.6.48/image/usr/bin/kilons-hello"
        header = image.read_bytes()[:20]
        if header[:5] != b"\x7fELF\x02" or header[18:20] != b"\x3e\x00":
            raise SystemExit("Package did not produce an AMD64 ELF")
        print("Portage resolution, ebuild and native kilons ELF image PASS")

if __name__ == "__main__":
    main()
