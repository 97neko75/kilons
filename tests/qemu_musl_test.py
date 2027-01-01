#!/usr/bin/env python3
"""Run selected native libc regressions through the guest's PS/2 shell."""
import argparse
import pathlib
import subprocess
import tempfile
import time
from guest_markers import find_marker
from qemu_core_test import send_keys

p=argparse.ArgumentParser()
p.add_argument("iso",type=pathlib.Path)
p.add_argument("commands",nargs="*",default=["muslcheck","posixcheck","sync24check","posix24check","p0check","v06check","nativecccheck","dlcheck"])
a=p.parse_args()
logdir=a.iso.resolve().parent/"guest-logs"
logdir.mkdir(parents=True,exist_ok=True)
with tempfile.NamedTemporaryFile(prefix="musl-",suffix=".log",dir=logdir,delete=False) as f:
    log=pathlib.Path(f.name)
print("Serial log:",log,flush=True)
with subprocess.Popen(["qemu-system-x86_64","-cpu","max","-m","512M","-cdrom",str(a.iso),
                       "-display","none","-serial",f"file:{log}","-monitor","stdio","-no-reboot"],
                      stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
    def wait(marker,offset,timeout=90):
        end=time.monotonic()+timeout
        while time.monotonic()<end and guest.poll() is None:
            data=log.read_bytes()
            found=find_marker(data,marker,offset)
            if found>=0:return found
            time.sleep(.1)
        raise RuntimeError(f"Timeout waiting for {marker!r}; see {log}\n"+log.read_text(errors="replace")[-5000:])
    try:
        offset=wait(b"pksh$ ",0)
        for command in a.commands:
            print("Running",command,flush=True)
            keys=[{"-":"minus"," ":"spc"}.get(c,c) for c in command]
            send_keys(guest,(*keys,"ret"))
            end=wait(b"pksh$ ",offset,180)
            data=log.read_bytes()[offset:end]
            print(data.decode(errors="replace"),flush=True)
            markers={
                "muslcheck":b"muslcheck: PASS",
                "posixcheck":b"posixcheck: PASS",
                "sync24check":b"sync24check: PASS",
                "posix24check":b"posix24check: PASS",
                "p0check":b"p0check: streams, robust mutex, cancellation, queued signals PASS",
                "v06check":b"v06check: PASS",
                "nativecccheck":b"nativecccheck: compile, link, execute PASS",
                "tccselfcheck":b"tccselfcheck: native compiler bootstrap and execution PASS",
                "dlcheck":b"dlcheck: ELF dependencies, constructors, symbols and unload PASS",
                "dynruntimecheck":b"dynruntimecheck: PASS",
                "tccdyncheck":b"tccdyncheck: PASS",
            }
            if (b"FAIL" in data or b"failed" in data or b"isolated user exception" in data
                    or (command in markers and markers[command] not in data)):
                raise RuntimeError("Guest regression failed: "+command)
            offset=end
    finally:
        guest.terminate()
        try:guest.wait(timeout=5)
        except subprocess.TimeoutExpired:guest.kill();guest.wait()
