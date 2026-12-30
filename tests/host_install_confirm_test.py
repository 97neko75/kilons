#!/usr/bin/env python3
"""Exercise confirmation with temporary files and a simulated block device."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

runner, image = (Path(p).resolve() for p in sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="kilons-confirm-") as tmp:
    tmp = Path(tmp)
    source, target = tmp / "source.img", tmp / "target.img"
    crc = 0
    with source.open("wb") as out, image.open("rb") as src:
        out.write(bytes(512))
        while chunk := src.read(1024 * 1024):
            crc = zlib.crc32(chunk, crc)
            out.write(chunk)
        size = out.tell() - 512
        out.seek(0)
        out.write(struct.pack("<8sQI", b"KILINST1", size, crc).ljust(512, b"\0"))
    env = os.environ | {"TEST_SOURCE": str(source), "TEST_TARGET": str(target)}
    with target.open("wb") as f:
        f.truncate(size + 8192 * 512)

    def run(answer, table="", args=()):
        p = subprocess.run([runner, *args], input=answer, capture_output=True,
                           env=env | {"TEST_TABLE": table}, timeout=120)
        return p.returncode, p.stdout, p.stderr

    # A blank disk also requires confirmation.
    rc, out, err = run(b"\n", args=("/dev/disk0",))
    assert rc and b"Continue? [y/N]" in out and b"cancelled" in out
    assert b"TEST_CLAIM" not in err and b"TEST_WRITE" not in err
    # Simulate an existing partition table and nonzero sector.
    with target.open("r+b") as f:
        f.seek(510); f.write(b"\x55\xaa")
    before = target.read_bytes()
    for table in ("gpt", "mbr"):
        for answer in (b"n\n", b"\n", b"", b"yes\n"):
            rc, out, err = run(answer, table, ("/dev/disk0",))
            assert rc and b"Warning: Target is not blank." in out and b"cancelled" in out
            assert table.upper().encode() in out
            assert b"TEST_CLAIM" not in err and b"TEST_WRITE" not in err
        rc, out, err = run(b"", table, ("--dry-run", "/dev/disk0"))
        assert rc == 0 and b"Preflight complete" in out and b"Continue?" not in out
        assert b"TEST_CLAIM" not in err and b"TEST_WRITE" not in err
    assert target.read_bytes() == before
    del before
    rc, out, err = run(b"y\n", "gpt", ("/dev/disk0",))
    assert rc and b"[3/3] Writing" in out and b"Installation incomplete" in out
    assert b"TEST_CLAIM=overwrite" in err and b"TEST_WRITE_ATTEMPT" in err
    with target.open("r+b") as f:
        f.seek(510); f.write(bytes(2))
    rc, out, err = run(b"Y\n", "", ("/dev/disk0",))
    assert rc and b"TEST_CLAIM=blank" in err and b"TEST_WRITE_ATTEMPT" in err
    for value in ("00112233-4455-4677-8899-aabbccddeeff",
                  "33221100554477468899aabbccddeeff"):
        rc, out, err = run(b"y\n", "", ("/dev/disk0", value))
        assert rc and b"TEST_CLAIM=blank" in err and b"TEST_WRITE_ATTEMPT" in err
    for value in ("00000000-0000-0000-0000-000000000000", "not-a-uuid",
                  "00112233_4455-4677-8899-aabbccddeeff"):
        rc, out, err = run(b"y\n", "", ("/dev/disk0", value))
        assert rc and b"A nonzero, unique UUID" in out
        assert b"TEST_CLAIM" not in err and b"TEST_WRITE" not in err
print("Installer confirmation, cancellation, dry-run and claim selection PASS")
