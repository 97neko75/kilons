#!/usr/bin/env python3
"""Pack nonzero disk sectors into a bounded Limine installation module."""
import argparse
import os
from pathlib import Path
import struct
import tempfile
import zlib

SECTOR = 512
LIMIT = 128 * 1024 * 1024
IMAGE_LIMIT = 1024 * 1024 * 1024
ENTRY = struct.Struct("<III")


def pack(source, output):
    size = source.stat().st_size
    if not source.is_file() or not size or size % SECTOR or size > IMAGE_LIMIT:
        raise ValueError("image must be sector aligned and at most 1 GiB")
    if output.exists() or output.is_symlink():
        raise ValueError("output already exists")
    entries, crc, packed = [], 0, 0
    with tempfile.TemporaryFile(dir=output.parent) as data, source.open("rb") as src:
        lba = 0
        while chunk := src.read(SECTOR):
            crc = zlib.crc32(chunk, crc)
            if any(chunk):
                if entries and entries[-1][0] + entries[-1][1] == lba:
                    entries[-1][1] += 1
                else:
                    entries.append([lba, 1, packed])
                data.write(chunk)
                packed += 1
            lba += 1
        if lba * SECTOR != size:
            raise ValueError("image size changed while packing")
        table = b"".join(ENTRY.pack(*entry) for entry in entries)
        padding = (-len(table)) % SECTOR
        header = struct.pack("<8sQIII", b"KILSPRS1", size, crc & 0xffffffff,
                             len(entries), zlib.crc32(table) & 0xffffffff).ljust(SECTOR, b"\0")
        if len(header) + len(table) + padding + packed * SECTOR > LIMIT:
            raise ValueError("packed module exceeds the Limine module size limit")
        data.seek(0)
        created = False
        try:
            with output.open("xb") as out:
                created = True
                out.write(header)
                out.write(table)
                out.write(bytes(padding))
                while chunk := data.read(1024 * 1024):
                    out.write(chunk)
                out.flush()
                os.fsync(out.fileno())
        except BaseException:
            if created:
                output.unlink()
            raise
    return output.stat().st_size


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("image", type=Path)
    p.add_argument("output", type=Path)
    args = p.parse_args()
    try:
        size = pack(args.image, args.output)
    except (OSError, ValueError) as exc:
        p.exit(1, f"make-install-payload: {exc}\n")
    print(f"Created {args.output} ({size} bytes; original {args.image.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
