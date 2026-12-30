#!/usr/bin/env python3
"""Repeat verified offline KILOFS deployment operations on disposable images."""
import argparse
import hashlib
from pathlib import Path
import random
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument("--build", type=Path, default=Path("build"))
p.add_argument("--cycles", type=int, default=20)
p.add_argument("--seed", type=int, default=680910)
args = p.parse_args()
if not 1 <= args.cycles <= 100000:
    p.error("--cycles must be in 1..100000")
build = args.build.resolve()
rng = random.Random(args.seed)
deploy, fsck = build / "kilons-deploy", build / "fsck.kilofs"

def run(*cmd):
    result = subprocess.run([str(x) for x in cmd], capture_output=True)
    if result.returncode:
        raise RuntimeError(f"{cmd}: {result.returncode}\n{result.stderr.decode(errors='replace')}")

def sha(path):
    return hashlib.sha256(path.read_bytes()).digest()

# Use the built target rootfs, with all changes restricted to a temporary copy.
with tempfile.TemporaryDirectory(prefix="kilons-storage-soak-") as tmp:
    d = Path(tmp)
    image, data, out = d / "test.kilofs", d / "data", d / "out"
    run(deploy, "install", build / "rootfs.kilofs", image)
    sizes = (0, 1, 4095, 4096, 4097, 65536, 65537, 100003)
    for cycle in range(args.cycles):
        size = sizes[cycle % len(sizes)] if cycle < len(sizes) else rng.choice(sizes)
        data.write_bytes(bytes(rng.getrandbits(8) for _ in range(size)))
        run(deploy, "update", image, "--file", "/var/tmp/soak", data)
        run(fsck, image)
        run(deploy, "extract", image, "/var/tmp/soak", out)
        if sha(data) != sha(out):
            raise RuntimeError(f"data mismatch at cycle {cycle}")
        out.unlink()
        if cycle % 3 == 2:
            run(deploy, "update", image, "--remove", "/var/tmp/soak")
            run(fsck, image)
        if (cycle + 1) % 100 == 0:
            print(f"{cycle + 1}/{args.cycles}", flush=True)
print(f"KILOFS offline storage soak PASS: cycles={args.cycles} seed={args.seed}")
