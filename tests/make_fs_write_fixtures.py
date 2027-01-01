#!/usr/bin/env python3
"""Create disposable FAT32 and exFAT volumes for the guest write test."""
import argparse
from pathlib import Path
import struct


def put(data, offset, fmt, *values):
    struct.pack_into("<" + fmt, data, offset, *values)


def checksum(data):
    value = 0
    for i, byte in enumerate(data):
        if i not in (106, 107, 112):
            value = (((value >> 1) | (value << 31)) + byte) & 0xffffffff
    return value


def exfat(path):
    data = bytearray(128 * 512)
    data[0:11] = b"\xeb\x76\x90EXFAT   "
    put(data, 72, "QIIII", 128, 24, 1, 25, 100)
    put(data, 96, "I", 2)
    put(data, 104, "H", 0x100)
    data[108], data[110], data[510], data[511] = 9, 1, 0x55, 0xaa
    value = checksum(data[:11 * 512])
    for pos in range(11 * 512, 12 * 512, 4):
        put(data, pos, "I", value)
    data[12 * 512:24 * 512] = data[:12 * 512]
    for i in range(5):
        put(data, 24 * 512 + 4 * i, "I", 0xffffffff)
    root, bitmap, up = 25 * 512, 26 * 512, 27 * 512
    data[root] = 0x81
    put(data, root + 20, "IQ", 3, 13)
    data[root + 32] = 0x82
    put(data, root + 52, "IQ", 4, 260)
    data[bitmap] = 7
    for i in range(128):
        put(data, up + 2 * i, "H", i - 32 if 97 <= i <= 122 else i)
    put(data, up + 256, "HH", 0xffff, 65536 - 128)
    value = 0
    for byte in data[up:up + 260]:
        value = (((value >> 1) | (value << 31)) + byte) & 0xffffffff
    put(data, root + 36, "I", value)
    path.write_bytes(data)


def fat32(path):
    sectors = 32 + 1024 + 65525
    data = bytearray(sectors * 512)
    put(data, 11, "H", 512)
    data[13], data[16] = 1, 2
    put(data, 14, "H", 32)
    put(data, 32, "II", sectors, 512)
    put(data, 44, "I", 2)
    put(data, 48, "HH", 1, 6)
    data[510:512] = b"\x55\xaa"
    for sector in (1, 7):
        pos = sector * 512
        put(data, pos, "I", 0x41615252)
        put(data, pos + 484, "IIII", 0x61417272, 65524, 3, 0)
        put(data, pos + 508, "I", 0xaa550000)
    for sector in (32, 544):
        put(data, sector * 512, "III", 0x0fffffff, 0x0fffffff, 0x0fffffff)
    path.write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    args.directory.mkdir(parents=True, exist_ok=True)
    fat32(args.directory / "fat32.img")
    exfat(args.directory / "exfat.img")
