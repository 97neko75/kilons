"""Exercise an authenticated native X11 client through the desktop's Xwayland."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time
from qemu_core_test import send_keys
from guest_markers import find_marker

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("iso",type=Path)
    args=parser.parse_args()
    iso=args.iso.resolve()
    with tempfile.NamedTemporaryFile(prefix="xwayland-",suffix=".log",dir=iso.parent,delete=False) as f:
        log=Path(f.name)
    print(f"Serial log: {log}",flush=True)
    cmd=["qemu-system-x86_64","-cdrom",str(iso),"-m","768M","-no-reboot",
         "-cpu","max","-display","none","-serial",f"file:{log}","-monitor","stdio"]
    with subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
        def wait(marker,start=0,timeout=90):
            end=time.monotonic()+timeout
            while time.monotonic()<end:
                data=log.read_bytes()
                pos=find_marker(data,marker,start)
                if pos>=0:return pos
                if guest.poll() is not None or b"CPU exception" in data:break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r}, log {log}\n"+log.read_text(errors="replace"))
        try:
            wait(b"Advanced options for kilons")
            send_keys(guest,("down","ret","down","down","ret"))
            pos=wait(b"kdesktop: first client tile presented")
            wait(b"x11-smoke: connected and mapped",pos)
            wait(b"kdesktop: window title X11 smoke test",pos)
            print("Native Xwayland and authenticated X11 window PASS",flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:guest.wait(timeout=3)
                except subprocess.TimeoutExpired:guest.kill();guest.wait()

if __name__=="__main__":main()
