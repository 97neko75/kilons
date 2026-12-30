#!/usr/bin/env python3
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib
import struct

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from importlib.machinery import SourceFileLoader
repair=SourceFileLoader('repair_gpt','tools/repair-gpt.py').load_module()
make=SourceFileLoader('make_disk','tools/make-disk-image.py').load_module()
build=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as d:
    p=Path(d);vol=p/'vol';disk=p/'disk';bad=p/'bad';out=p/'out'
    subprocess.run([build/'mkfs.kilofs',vol,'128'],check=True,stdout=subprocess.DEVNULL)
    make.create(vol,disk,'gpt')
    raw=bytearray(disk.read_bytes());raw[512+16]^=1;bad.write_bytes(raw)
    repair.repair(bad,out)
    with out.open('rb') as f:
        size=out.stat().st_size//512
        assert repair.inspect(f,size,1) and repair.inspect(f,size,size-1)
    assert bad.read_bytes()==raw
    try: repair.repair(bad,out)
    except FileExistsError: pass
    else: raise AssertionError('overwrote destination')
    raw[-512+16]^=1;bad.write_bytes(raw)
    try: repair.repair(bad,p/'fail')
    except ValueError: pass
    else: raise AssertionError('accepted two invalid tables')
    assert not (p/'fail').exists()
print('GPT offline repair, source preservation and refusal PASS')
