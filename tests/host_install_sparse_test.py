#!/usr/bin/env python3
"""Verify packed install media through the kernel's actual sector reader."""
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import zlib

runner, real_image = (Path(p).resolve() for p in sys.argv[1:])
packer = Path(__file__).resolve().parents[1] / "tools/make-install-payload.py"


def run(*args, ok=True):
    result = subprocess.run([str(a) for a in args], capture_output=True)
    if (result.returncode == 0) != ok:
        raise AssertionError(f"{args}: {result.stdout!r} {result.stderr!r}")


with tempfile.TemporaryDirectory(prefix="kilons-sparse-test-") as tmp:
    tmp = Path(tmp)
    rng = random.Random(97)
    mixed = tmp / "mixed.img"
    mixed.write_bytes(bytes(1024) + rng.randbytes(512) + bytes(512) +
                      rng.randbytes(1024) + bytes(1536) + rng.randbytes(512))
    empty = tmp / "zero.img"
    empty.write_bytes(bytes(2048))
    # The expanded disk can exceed 128 MiB while the packed module stays
    # small. This covers a 64 MiB ESP plus a 128 MiB root filesystem.
    large = tmp / "large-sparse.img"
    with large.open("wb") as f:
        f.write(rng.randbytes(512))
        f.seek(192 * 1024 * 1024 - 512)
        f.write(rng.randbytes(512))
    for image in (mixed, empty, large, real_image):
        payload = tmp / (image.name + ".payload")
        run(sys.executable, packer, image, payload)
        crc = 0
        with image.open("rb") as f:
            while chunk := f.read(1024 * 1024):
                crc = zlib.crc32(chunk, crc)
        run(runner, payload, image, f"{crc:08x}")
        # Existing destinations and unaligned source files must be rejected.
        before = payload.read_bytes()
        run(sys.executable, packer, image, payload, ok=False)
        assert payload.read_bytes() == before
    data = bytearray((tmp / "mixed.img.payload").read_bytes())
    broken = tmp / "broken"
    for offset in (0, 512, 512 + 4, 512 + 8):
        bad = bytearray(data)
        bad[offset] ^= 1
        broken.write_bytes(bad)
        run(runner, broken, "--reject")
    # A valid table CRC must not bypass extent bounds and ordering checks.
    count = struct.unpack_from("<I", data, 20)[0]
    struct.pack_into("<I", data, 512 + 4, 0xffffffff)
    struct.pack_into("<I", data, 24, zlib.crc32(data[512:512 + count * 12]))
    broken.write_bytes(data)
    run(runner, broken, "--reject")
    unaligned = tmp / "unaligned"
    unaligned.write_bytes(b"x")
    run(sys.executable, packer, unaligned, tmp / "unused", ok=False)
print("Sparse installer module round-trip, zero sectors and corruption PASS")
