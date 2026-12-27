#!/usr/bin/env python3
"""Validate the bounded kilons amd64 ELF64 loader's assumptions."""
import glob
import struct
import re
import subprocess
from pathlib import Path
ROOT = 0x32000000
layout = Path("kernel/include/kilons/vm.h").read_text()
image_pages = int(re.search(r"^#define VM_IMAGE_PAGES (\d+)U$", layout, re.M)[1])
program_limit = int(re.search(r"^#define VM_USER_PROGRAM_BYTES \((\d+)U\*1024U\)$", layout, re.M)[1])*1024
IMAGE_END = ROOT + image_pages * 4096
all_elf = sorted(glob.glob('build/user_*.elf'))
if not all_elf:
    raise SystemExit('FAIL: no ELF images built')
for filename in all_elf:
    data = Path(filename).read_bytes()
    if len(data) > program_limit:
        raise SystemExit(f'FAIL: {filename}: exceeds kernel ELF staging limit')
    if data[:6] != b'\x7fELF\x02\x01':
        raise SystemExit(f'FAIL: {filename}: not ELF64 little-endian')
    kind, machine, version = struct.unpack_from('<HHI', data, 16)
    entry, phoff = struct.unpack_from('<QQ', data, 24)
    # A C function cannot be the ELF entry point. The kernel starts with a
    # 16-byte-aligned RSP, while an AMD64 C function expects the return-address
    # slot already pushed. Require the shared assembly crt0 for every program.
    symbols = subprocess.check_output(['readelf', '-sW', filename], text=True)
    starts, mains = [], []
    for line in symbols.splitlines():
        match = re.match(r'\s*\d+:\s+([0-9a-f]+)\s+\d+\s+FUNC\s+\S+\s+\S+\s+\S+\s+(\S+)', line)
        if match and match[2] == '_start':
            starts.append(int(match[1], 16))
        if match and match[2] == 'main':
            mains.append(int(match[1], 16))
    if len(starts) != 1 or len(mains) != 1 or entry != starts[0] or entry == mains[0]:
        raise SystemExit(f'FAIL: {filename}: entry must be crt0 _start, separate from main')
    phentsize, phnum = struct.unpack_from('<HH', data, 54)
    if (kind, machine, version) != (2, 62, 1) or phentsize != 56:
        raise SystemExit(f'FAIL: {filename}: unexpected ELF header')
    if phoff + phnum * phentsize > len(data) or not phnum:
        raise SystemExit(f'FAIL: {filename}: bad headers')
    executable = False
    intervals = []
    for i in range(phnum):
        flags_type, flags, offset, address, _, filesize, memsize, _ = struct.unpack_from(
            '<IIQQQQQQ', data, phoff+i*phentsize)
        if flags_type != 1 or memsize == filesize == 0:
            continue
        if (flags & 3) == 3 or address < ROOT or address+memsize > IMAGE_END:
            raise SystemExit(f'FAIL: {filename}: W^X violation or VA overflow')
        if filesize > memsize or offset+filesize > len(data):
            raise SystemExit(f'FAIL: {filename}: filesz/memsz out of bounds')
        for begin, end in intervals:
            if begin < address+memsize and address < end:
                raise SystemExit(f'FAIL: {filename}: overlapping segments')
        intervals.append((address,address+memsize))
        if flags&1 and address <= entry < address+memsize:
            executable = True
    if not executable:
        raise SystemExit(f'FAIL: {filename}: entry is not in executable segment')
print(f'ELF64 crt0/W^X/VA/size bounds PASS ({len(all_elf)} programs)')
