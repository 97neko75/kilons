#!/usr/bin/env python3
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
def run(*args, ok=True):
    result = subprocess.run([str(build / args[0]), *map(str,args[1:])], capture_output=True, text=True)
    if (result.returncode == 0) != ok:
        raise RuntimeError(f"{args}: {result.stdout} {result.stderr}")
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)
    a,b,c=p/'a',p/'b',p/'c'
    run('mkfs.kilofs',a,128)
    digest=hashlib.sha256(a.read_bytes()).digest()
    run('grow.kilofs',a,b,2048)
    run('fsck.kilofs',b)
    run('grow.kilofs',b,c,2304)
    run('fsck.kilofs',c)
    run('grow.kilofs',a,b,2048,ok=False)
    run('grow.kilofs',a,p/'bad',64,ok=False)
    run('grow.kilofs',a,p/'bad',1025,ok=False)
    assert not (p/'bad').exists()
    assert hashlib.sha256(a.read_bytes()).digest()==digest
print('KILOFS offline growth, group boundaries and source preservation PASS')
