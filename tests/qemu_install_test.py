#!/usr/bin/env python3
"""Install to a disposable QEMU disk, cancel and confirm overwrite, then boot it."""
from guest_markers import find_marker
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
from qemu_core_test import send_keys

# The installer separates the size and table with two spaces. Accept horizontal
# whitespace between fields so presentation changes do not hide a valid disk.
DISK_LINE = re.compile(
    rb"(?m)^[ \t]*([0-9]+)\.[ \t]+(/dev/disk[0-9]+)"
    rb"[ \t]+[0-9]+[ \t]+MiB[ \t]+table=[0-9]+[ \t]*\r?$"
)

def install_disks(serial):
    return DISK_LINE.findall(serial)

def keys(text):
    special = {" ": "spc", "/": "slash", ".": "dot", "-": "minus",
               ">": "shift-dot", "\n": "ret"}
    return tuple("shift-" + c.lower() if c.isupper() else special.get(c,c) for c in text)

def digest(path):
    h=hashlib.sha256()
    with path.open("rb") as f:
        while chunk:=f.read(1024*1024): h.update(chunk)
    return h.digest()

def controller(kind, disk):
    drive=f"file={disk},format=raw"
    if kind=="ata":
        return ["-drive", drive+",if=ide,index=0,media=disk"]
    if kind=="ahci":
        return ["-device","ich9-ahci,id=ahci","-drive",drive+",if=none,id=target",
                "-device","ide-hd,drive=target,bus=ahci.0"]
    return ["-drive",drive+",if=none,id=target",
            "-device","nvme,drive=target,serial=KILONS_INSTALL_TEST"]

def exercise(build, kind, firmware):
    iso=build/"kilons-install.iso"
    logdir=build/"guest-logs"
    logdir.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kilons-install-guest-") as tmp:
        disk=Path(tmp)/"target.img"
        # The image contains a 64 MiB ESP and a 64 MiB root plus GPT.
        # Leave room for the complete image and backup partition table.
        with disk.open("wb") as f: f.truncate(256*1024*1024)
        def boot(mode, action):
            with tempfile.NamedTemporaryFile(prefix=f"install-{kind}-{mode}-",suffix=".log",
                                             dir=logdir,delete=False) as f:
                log=Path(f.name)
            print(f"{kind} {mode}: {log}",flush=True)
            args=["qemu-system-x86_64","-m","512M","-no-reboot","-display","none",
                  "-serial",f"file:{log}","-monitor","stdio"]+controller(kind,disk)
            if firmware: args+=["-bios",str(firmware)]
            args+=["-boot","c"] if mode.startswith("disk") else ["-boot","d","-cdrom",str(iso)]
            with subprocess.Popen(args,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
                def wait(marker, start=0, timeout=120):
                    deadline=time.monotonic()+timeout
                    while time.monotonic()<deadline:
                        data=log.read_bytes()
                        at = find_marker(data, marker, start)
                        if at>=0:return at
                        if guest.poll() is not None or b"kilons: ERROR" in data:break
                        time.sleep(.1)
                    raise RuntimeError(f"Missing {marker!r}; {log}\n"+log.read_text(errors="replace")[-12000:])
                try:
                    action(guest,wait,log)
                finally:
                    if guest.poll() is None:
                        guest.terminate()
                        try:guest.wait(timeout=5)
                        except subprocess.TimeoutExpired:guest.kill();guest.wait()
        snapshot=Path(tmp)/"before-refusal.img"
        def install(guest,wait,log,answer=b"y",existing=False):
            off=wait(b"Disk number (empty to cancel): ")
            if answer==b"n":
                # UEFI firmware may update files on the ESP while booting.
                # Snapshot only after firmware has handed off to the installer.
                shutil.copyfile(disk,snapshot)
            # The installer lists only explicitly marked whole physical disks.
            serial=log.read_bytes()[:off]
            matches=install_disks(serial)
            if len(matches)!=1:
                raise RuntimeError(f"Expected one test disk: {matches}; log: {log}\n" +
                                   serial.decode(errors="replace")[-12000:])
            number,path=matches[0];path=path.decode()
            send_keys(guest,keys(number.decode()+"\n"))
            if existing:
                off=wait(b"Warning: Target is not blank.",off,timeout=240)
                off=wait(b"Continue? [y/N] ",off)
                send_keys(guest,keys(answer.decode()+"\n"))
                if answer==b"n":
                    off=wait(b"Installation cancelled.",off)
                else:
                    off=wait(b"Installation complete.",off,timeout=1800)
            else:
                off=wait(b"Continue? [y/N] ",off,timeout=240)
                send_keys(guest,keys(answer.decode()+"\n"))
                off=wait(b"Installation complete.",off,timeout=1800)
            # Let the guest close the target and power down before hashing it.
            # Killing QEMU at the first refusal message races process cleanup.
            wait(b"pksh$ ",off)
            send_keys(guest,keys("shutdown\n"))
            wait(b"ACPI: sending S5 power-off request",off,timeout=30)
            if guest.wait(timeout=30):raise RuntimeError("shutdown failed")
        boot("install",install)
        boot("refuse",lambda g,w,l:install(g,w,l,b"n",existing=True))
        if digest(disk)!=digest(snapshot):
            first=None
            with disk.open("rb") as actual,snapshot.open("rb") as original:
                offset=0
                while True:
                    a,b=actual.read(512),original.read(512)
                    if a!=b:
                        first=offset//512
                        break
                    if not a:break
                    offset+=len(a)
            raise RuntimeError(f"cancelled installation modified the disk at sector {first}")
        boot("overwrite",lambda g,w,l:install(g,w,l,b"y",existing=True))
        def installed(guest,wait,log,verify):
            off=wait(b"kilons: installed KILOFS root mounted by UUID")
            if verify=="recovered":
                wait(b"kilons: dirty installed KILOFS checked and recovered")
            off=wait(b"pksh$ ",off)
            if not verify:
                send_keys(guest,keys("echo saved > /var/tmp/install-check\n"))
                off=wait(b"pksh$ ",off)
                # fsync the file before simulating a power cut.
                send_keys(guest,keys("sync\n"))
                wait(b"pksh$ ",off)
                return
            send_keys(guest,keys("cat /var/tmp/install-check\n"))
            off=wait(b"\nsaved\r\npksh$ ",off)
            send_keys(guest,keys("shutdown\n"))
            wait(b"ACPI: sending S5 power-off request",off,timeout=30)
            if guest.wait(timeout=30):raise RuntimeError("shutdown failed")
        boot("disk",lambda g,w,l:installed(g,w,l,False))
        boot("disk-recovery",lambda g,w,l:installed(g,w,l,"recovered"))
        boot("disk",lambda g,w,l:installed(g,w,l,True))
    print(f"{kind} install, overwrite cancellation/confirmation, independent boot and persistence PASS",flush=True)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--build",type=Path,default=Path("build"))
    p.add_argument("--controller",choices=("ata","ahci","nvme","all"),default="ata")
    p.add_argument("--bios",type=Path,help="optional QEMU firmware image")
    a=p.parse_args()
    for kind in ("ata","ahci","nvme") if a.controller=="all" else (a.controller,):
        exercise(a.build.resolve(),kind,a.bios.resolve() if a.bios else None)
if __name__=="__main__":main()
