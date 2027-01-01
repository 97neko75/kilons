#!/usr/bin/env python3
"""Exercise Limine AP startup and the kernel worker self-test on a 4-CPU guest."""
import argparse
import re
from pathlib import Path
import subprocess
import tempfile
import time
from qemu_core_test import send_keys
from qemu_storage_test import keys

def main():
    p=argparse.ArgumentParser()
    p.add_argument("iso",type=Path)
    args=p.parse_args()
    logs=args.iso.resolve().parent/"guest-logs"
    logs.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="smp-4cpu-",suffix=".log",dir=logs,delete=False) as f:
        log=Path(f.name)
    print(f"SMP guest serial log: {log}",flush=True)
    cmd=["qemu-system-x86_64","-smp","4","-m","512M","-cdrom",str(args.iso),
         "-no-reboot","-display","none","-serial",f"file:{log}","-monitor","stdio"]
    with subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
        def wait(mark,timeout=90,offset=0):
            until=time.monotonic()+timeout
            while time.monotonic()<until:
                data=log.read_bytes()
                pos=data.find(mark,offset)
                if pos>=0:return pos+len(mark)
                if guest.poll() is not None or b"kilons: ERROR" in data:break
                time.sleep(.1)
            raise RuntimeError(f"Missing {mark!r} in {log}\n"+log.read_text(errors="replace"))
        try:
            wait(b"kilons: online kernel worker CPUs: 4")
            wait(b"kilons: SMP worker ranges self-test PASS")
            wait(b"]$ ")
            send_keys(guest,(*"echo","spc",*"smp","ret"))
            wait(b"\nsmp\r\n")
            send_keys(guest,keys("sudo smpcheck --multi\n"))
            start=wait(b"smpcheck: CPUs mask=",timeout=120)
            end=wait(b"\n",timeout=120,offset=start)
            line=log.read_bytes()[start:end].strip()
            match=re.fullmatch(rb"([0-9a-f]+) PASS",line)
            if not match or int(match.group(1),16).bit_count()<2:
                raise RuntimeError(f"Invalid SMP result {line!r}: {log}")
            print("QEMU 4-CPU kernel workers and user processes PASS",flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:guest.wait(timeout=3)
                except subprocess.TimeoutExpired:guest.kill();guest.wait()
if __name__=="__main__":main()
