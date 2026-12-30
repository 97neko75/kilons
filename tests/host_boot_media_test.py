#!/usr/bin/env python3
"""Exercise staging, refusal and cleanup without requiring xorriso or QEMU."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, ok=True, env=None):
    result = subprocess.run([str(arg) for arg in args], capture_output=True, env=env)
    if (result.returncode == 0) != ok:
        raise AssertionError(f"{args}: {result.returncode}\n{result.stderr.decode(errors='replace')}")
    return result


def executable(path, source):
    path.write_text("#!/usr/bin/env python3\n" + source)
    path.chmod(0o755)


parser = argparse.ArgumentParser()
parser.add_argument("--build", type=Path, required=True)
build = parser.parse_args().build.resolve()
with tempfile.TemporaryDirectory(prefix="kilons-media-test-") as tmp:
    d = Path(tmp)
    asm, elf = d / "test.S", d / "test.elf"
    asm.write_text(".global _start\n.text\n_start:\n mov $60, %rax\n xor %rdi, %rdi\n syscall\n")
    run(os.environ.get("CC", "cc"), "-nostdlib", "-static", "-no-pie",
        "-Wl,--build-id=none", asm, "-o", elf)
    root = d / "root.kilofs"
    run(build / "mkrootfs.kilofs", root, "128", f"/sbin/init={elf}", "/bin/sh=@/sbin/init")
    assets = d / "limine"
    assets.mkdir()
    for name in ("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin",
                 "LICENSE", "3RDPARTY.md", "BOOTX64.EFI"):
        (assets / name).write_text(name)
    executable(assets / "limine", """
import sys
from pathlib import Path
assert sys.argv[1] == 'bios-install'
with Path(sys.argv[2]).open('ab') as f: f.write(b'BIOS')
""")
    objcopy = d / "objcopy"
    executable(objcopy, """
import shutil, sys
assert sys.argv[1] == '--strip-debug'
shutil.copyfile(sys.argv[2], sys.argv[3])
""")
    xorriso = d / "xorriso"
    executable(xorriso, """
import hashlib, json, os, sys
from pathlib import Path
if os.environ.get('FAIL_ISO'): sys.exit(1)
tree, out = Path(sys.argv[-3]), Path(sys.argv[-1])
files = {str(p.relative_to(tree)): hashlib.sha256(p.read_bytes()).hexdigest()
         for p in tree.rglob('*') if p.is_file()}
out.write_text(json.dumps(files, sort_keys=True))
""")
    config, license = d / "limine.conf", d / "license"
    config.write_text("test config")
    license.write_text("test license")
    output = d / "boot.iso"
    command = [sys.executable, "tools/make-boot-media.py", "--rootfs", root,
               "--initramfs", root, "--kernel", elf, "--config", config,
               "--limine-dir", assets, "--deploy", build / "kilons-deploy",
               "--output", output, "--objcopy", objcopy, "--xorriso", xorriso,
               "--license", license, "license.txt"]
    payload=d/"payload"
    payload.write_bytes(b"KILINST1".ljust(512,b"\0"))
    command+=["--install-payload",payload]
    run(*command)
    assert output.read_bytes().endswith(b"BIOS")
    manifest = json.loads(output.read_bytes()[:-4])
    for name in ("boot/kilons/kernel.elf", "boot/kilons/rootfs.kilofs",
                 "boot/kilons/initramfs.img", "boot/kilons/install.img", "boot/limine/limine.conf",
                 "boot/limine/limine-bios.sys", "EFI/BOOT/BOOTX64.EFI",
                 "boot/kilons/license.txt"):
        assert name in manifest, name
    original = output.read_bytes()
    run(*command, ok=False)
    assert output.read_bytes() == original
    output.unlink()
    run(*command, ok=False, env=dict(os.environ, FAIL_ISO="1"))
    assert not output.exists() and not list(d.glob(".kilons-media-*"))
    payload.write_bytes(b"bad")
    run(*command, ok=False)
    assert not output.exists() and not list(d.glob(".kilons-media-*"))
    payload.write_bytes(b"KILINST1".ljust(512,b"\0"))
    invalid = d / "invalid"
    invalid.write_bytes(bytes(128 * 4096))
    bad = list(command)
    bad[bad.index("--rootfs") + 1] = invalid
    run(*bad, ok=False)
    assert not output.exists() and not list(d.glob(".kilons-media-*"))
    bad = list(command)
    bad[bad.index("--kernel") + 1] = invalid
    run(*bad, ok=False)
    assert not output.exists() and not list(d.glob(".kilons-media-*"))
    bad = list(command)
    bad[bad.index("--license") + 2] = "../escape"
    run(*bad, ok=False)
    assert not output.exists() and not (d / "escape").exists()
print("Boot media staging, payloads, refusal and cleanup PASS")
