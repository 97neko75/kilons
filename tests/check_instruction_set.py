#!/usr/bin/env python3
"""Check function instructions only, not rodata embedded in .text."""
import glob
import re
import subprocess
files = sorted(glob.glob('build/user_*.elf'))
if not files:
    raise SystemExit('FAIL: no user ELF64 images')
for path in files:
    symbols = subprocess.check_output(['readelf','-sW',path],text=True)
    ranges = []
    for line in symbols.splitlines():
        # GCC can place constant switch tables in .text with a local t symbol.
        match = re.match(r'\s*\d+:\s+([0-9a-f]+)\s+(\d+)\s+FUNC\s+',line)
        if match:
            address,size = int(match[1],16),int(match[2])
            if size:ranges.append((address,address+size))
    code = subprocess.check_output(['objdump','-d','--no-show-raw-insn',path],text=True)
    for line in code.splitlines():
        match = re.match(r'\s*([0-9a-f]+):\s+([a-z0-9]+)(.*)',line)
        if not match:
            continue
        address = int(match[1],16)
        if not any(lo <= address < hi for lo,hi in ranges):
            continue
        mnemonic, operands = match[2], match[3]
        # FXSAVE covers x87, MMX and SSE2. AVX/XSAVE state is not enabled.
        if (mnemonic.startswith(('v','xsave','xrstor')) or
                re.search(r'%(?:ymm|zmm|k[0-7])',operands)):
            raise SystemExit(f'FAIL: unsupported extended-state instruction in {path}: {line.strip()}')
print(f'User ELF64 x87/SSE state bounds PASS ({len(files)} programs)')
