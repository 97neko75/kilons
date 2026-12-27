#!/usr/bin/env python3
"""Generate compact wide-character tables from Unicode 15.1 UCD text files.

Usage: python3 tools/unicode/generate.py /path/to/ucd > system/libc/unicode_tables.h
Unicode data is covered by tools/unicode/UNICODE-LICENSE.txt.
"""
from pathlib import Path
import sys

root = Path(sys.argv[1])
limit = 0x110000
# Alphabetic, lower, upper, whitespace, blank, control, printable, zero width, wide.
ALPHA, LOWER, UPPER, SPACE, BLANK, CONTROL, PRINT, ZERO, WIDE = (1 << n for n in range(9))
flags = [0] * limit
lower, upper = {}, {}

def properties(filename, wanted):
    for line in (root / filename).read_text().splitlines():
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        span, prop = (x.strip() for x in line.split(';')[:2])
        if prop not in wanted:
            continue
        ends = span.split('..')
        yield int(ends[0], 16), int(ends[-1], 16), wanted[prop]

first = None
for line in (root / 'UnicodeData.txt').read_text().splitlines():
    fields = line.split(';')
    cp, name, category = int(fields[0], 16), fields[1], fields[2]
    if name.endswith(', First>'):
        first = cp
        continue
    start = first if name.endswith(', Last>') and first is not None else cp
    first = None
    for c in range(start, cp + 1):
        if category not in ('Cc', 'Cf', 'Cs', 'Cn', 'Zl', 'Zp'):
            flags[c] |= PRINT
        if category == 'Cc':
            flags[c] |= CONTROL
        if category in ('Mn', 'Me', 'Cf'):
            flags[c] |= ZERO
    if fields[12]:
        upper[cp] = int(fields[12], 16)
    if fields[13]:
        lower[cp] = int(fields[13], 16)
    if category == 'Zs':
        flags[cp] |= BLANK

for a, b, prop in properties('DerivedCoreProperties.txt', {'Alphabetic': ALPHA, 'Lowercase': LOWER, 'Uppercase': UPPER}):
    for c in range(a, b + 1):
        flags[c] |= prop
for a, b, prop in properties('PropList.txt', {'White_Space': SPACE}):
    for c in range(a, b + 1):
        flags[c] |= prop
flags[9] |= BLANK
for a, b, prop in properties('EastAsianWidth.txt', {'W': WIDE, 'F': WIDE}):
    for c in range(a, b + 1):
        flags[c] |= prop

print('/* Generated from Unicode 15.1 UCD by tools/unicode/generate.py.\n'
      ' * Modified into compact property ranges and simple case mappings.\n'
      ' * Copyright © 2023 Unicode, Inc. See tools/unicode/UNICODE-LICENSE.txt. */')
print('static const struct unicode_range unicode_ranges[] = {')
start = 0
for c in range(1, limit + 1):
    if c == limit or flags[c] != flags[start]:
        if flags[start]:
            print(f'    {{0x{start:x},0x{c-1:x},{flags[start]}}},')
        start = c
print('};')
for name, mappings in [('lower', lower), ('upper', upper)]:
    print(f'static const struct unicode_case unicode_{name}[] = {{')
    entries = sorted((c, v-c) for c,v in mappings.items())
    i = 0
    while i < len(entries):
        start, delta = entries[i]
        end = start
        i += 1
        while i < len(entries) and entries[i] == (end+1, delta):
            end += 1
            i += 1
        print(f'    {{0x{start:x},0x{end:x},{delta}}},')
    print('};')
