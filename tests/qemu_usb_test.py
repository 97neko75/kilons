#!/usr/bin/env python3
"""Check xHCI keyboard input, USB BOT reads and unplug using a disposable image."""
import argparse
from pathlib import Path
import selectors
import shutil
import subprocess
import tempfile
import time
from qemu_core_test import send_keys
from qemu_storage_test import keys

def exercise(build):
    logs=build/"guest-logs"
    logs.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kilons-usb-") as tmp:
        disk=Path(tmp)/"usb.kilofs"
        shutil.copyfile(build/"rootfs.kilofs",disk)
        with tempfile.NamedTemporaryFile(prefix="usb-",suffix=".log",dir=logs,delete=False) as f:
            log=Path(f.name)
        print(f"USB guest serial log: {log}",flush=True)
        # Disable the PS/2 controller so sendkey must reach the guest through
        # the USB keyboard. Otherwise a working PS/2 keyboard can mask a
        # broken USB HID input path.
        cmd=["qemu-system-x86_64","-machine","pc,i8042=off","-m","512M","-cdrom",str(build/"kilons.iso"),
             "-boot","d","-no-reboot","-display","none","-serial",f"file:{log}",
             "-monitor","stdio","-device","qemu-xhci,id=xhci",
             "-drive",f"file={disk},format=raw,if=none,id=usbdrive",
             "-device","usb-storage,drive=usbdrive,bus=xhci.0,id=usbstore",
             "-device","usb-kbd,bus=xhci.0,id=usbkeyboard",
             "-device","usb-mouse,bus=xhci.0,id=usbmouse"]
        with subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
            def wait(marker,start=0,timeout=90):
                deadline=time.monotonic()+timeout
                while time.monotonic()<deadline:
                    data=log.read_bytes()
                    pos=data.find(marker,start)
                    if pos>=0:return pos+len(marker)
                    if guest.poll() is not None or b"kilons: ERROR" in data:break
                    time.sleep(.1)
                raise RuntimeError(f"Missing {marker!r} in {log}\n"+log.read_text(errors="replace"))
            def command(text,start):
                send_keys(guest,keys(text+"\n"))
                return wait(b"]$ ",start)
            def monitor(text):
                # send_keys has already synchronized on the monitor prompt.
                with selectors.DefaultSelector() as sel:
                    sel.register(guest.stdout,selectors.EVENT_READ)
                    guest.stdin.write((text+"\n").encode());guest.stdin.flush()
                    data=b"";deadline=time.monotonic()+10
                    while time.monotonic()<deadline:
                        if not sel.select(deadline-time.monotonic()):break
                        chunk=guest.stdout.read(4096)
                        if not chunk:break
                        data+=chunk
                        if b"(qemu) " in data:
                            if b"Error" in data:raise RuntimeError(data.decode(errors="replace"))
                            return
                    raise RuntimeError(f"Monitor command timed out: {text}")
            try:
                offset=wait(b"]$ ")
                # USB enumeration is polled by the kernel after user startup.
                time.sleep(3)
                send_keys(guest,keys("sudo lsblk\n"))
                offset=wait(b"/dev/disk1",offset)
                offset=wait(b"]$ ",offset)
                offset=command("mkdir /tmp/usb",offset)
                offset=command("sudo mount -t kilofs /dev/disk1 /tmp/usb",offset)
                send_keys(guest,keys("ls /tmp/usb/bin\n"))
                offset=wait(b"pksh",offset)
                offset=wait(b"]$ ",offset)
                offset=command("sudo umount /tmp/usb",offset)
                monitor("device_del usbstore")
                time.sleep(2)
                send_keys(guest,keys("sudo lsblk\n"))
                end=wait(b"]$ ",offset)
                listing=log.read_bytes()[offset:end]
                # The device node may remain, but lsblk must not report it
                # as an online disk. The block layer rejects subsequent I/O.
                if b"/dev/disk0" not in listing or b"/dev/disk1 " in listing:
                    raise RuntimeError(f"Unexpected disk listing after unplug: {listing!r}; {log}")
                offset=end
                send_keys(guest,keys("shutdown\n"))
                if guest.wait(timeout=20)!=0:raise RuntimeError(f"Shutdown failed: {log}")
                print("QEMU xHCI USB keyboard and BOT mount/read/unmount and unplug PASS",flush=True)
            finally:
                if guest.poll() is None:
                    guest.terminate()
                    try:guest.wait(timeout=3)
                    except subprocess.TimeoutExpired:guest.kill();guest.wait()

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--build",type=Path,default=Path("build"))
    exercise(p.parse_args().build.resolve())
