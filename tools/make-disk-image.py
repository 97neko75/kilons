#!/usr/bin/env python3
"""Wrap an existing KILOFS volume in a new, disposable GPT or MBR disk image."""
import argparse
import os
from pathlib import Path
import shutil
import struct
import uuid
import zlib

SECTOR = 512
START = 2048

def create(source, output, table):
    size = source.stat().st_size
    if size < 4096 or size % 4096 or size > 128 * 1024 * 1024:
        raise ValueError("KILOFS volume must be 4 KiB aligned and at most 128 MiB")
    if not source.is_file():
        raise ValueError("source must be a regular file")
    with source.open("rb") as volume:
        header = volume.read(16)
        if len(header) != 16 or header[:4] != b"KFS1" or struct.unpack_from("<I", header, 8)[0] != 4096:
            raise ValueError("source is not a KILOFS image")
        if struct.unpack_from("<I", header, 12)[0] * 4096 != size:
            raise ValueError("KILOFS superblock size does not match the image")
        volume.seek(0)
        sectors = size // SECTOR
        total = START + sectors + (34 if table == "gpt" else 0)
        mbr = bytearray(SECTOR)
        mbr[510:512] = b"\x55\xaa"
        mbr[450] = 0xee if table == "gpt" else 0x83
        struct.pack_into("<II", mbr, 454, 1 if table == "gpt" else START,
                         min(total - 1, 0xffffffff) if table == "gpt" else sectors)
        # O_EXCL rejects existing files, symlinks and device paths.
        fd = os.open(output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        try:
            with os.fdopen(fd, "wb") as out:
                out.truncate(total * SECTOR)
                out.write(mbr)
                if table == "gpt":
                    entries = bytearray(128 * 128)
                    entries[:16] = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4").bytes_le
                    entries[16:32] = uuid.uuid4().bytes_le
                    struct.pack_into("<QQ", entries, 32, START, START + sectors - 1)
                    label = "kilons KILOFS".encode("utf-16le")
                    entries[56:56 + len(label)] = label
                    disk_id = uuid.uuid4().bytes_le
                    def header(current, backup, entries_lba):
                        h = bytearray(SECTOR)
                        struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 0x10000,
                            92, 0, 0, current, backup, 34, total - 34, disk_id,
                            entries_lba, 128, 128, zlib.crc32(entries))
                        struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
                        return h
                    out.seek(SECTOR); out.write(header(1, total - 1, 2)); out.write(entries)
                    out.seek((total - 33) * SECTOR)
                    out.write(entries); out.write(header(total - 1, 1, total - 33))
                out.seek(START * SECTOR)
                shutil.copyfileobj(volume, out, 1024 * 1024)
                out.flush()
                os.fsync(out.fileno())
        except BaseException:
            os.unlink(output)
            raise

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("volume", type=Path, help="clean KILOFS volume")
    p.add_argument("output", type=Path, help="new image file; must not exist")
    p.add_argument("--table", choices=("gpt", "mbr"), default="gpt")
    a = p.parse_args()
    try:
        create(a.volume, a.output, a.table)
    except (OSError, ValueError) as e:
        p.exit(1, f"make-disk-image: {e}\n")
    print(f"Created {a.output} ({a.table}, KILOFS partition 1)")

if __name__ == "__main__":
    main()
