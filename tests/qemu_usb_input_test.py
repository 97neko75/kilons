#!/usr/bin/env python3
"""Verify USB keyboard and mouse events with the PS/2 controller disabled."""
import argparse
from pathlib import Path
import selectors
import subprocess
import tempfile
import time

from qemu_core_test import send_keys
from qemu_storage_test import keys


def exercise(build, hub=False):
    logs = build / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="usb-input-", suffix=".log", dir=logs,
                                     delete=False) as f:
        log = Path(f.name)
    print(f"USB input guest serial log: {log}", flush=True)
    cmd = ["qemu-system-x86_64", "-machine", "pc,i8042=off", "-m", "512M",
           "-cdrom", str(build / "kilons-test.iso"), "-boot", "d", "-no-reboot",
           "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
           "-device", "qemu-xhci,id=xhci", "-device", "usb-kbd,bus=xhci.0",
           "-device", "usb-mouse,bus=xhci.0"]
    if hub:
        cmd=cmd[:cmd.index("usb-kbd,bus=xhci.0")-1]
        cmd += ["-device","usb-hub,id=hub,bus=xhci.0,port=1",
                "-device","usb-kbd,bus=xhci.0,port=1.1",
                "-device","usb-mouse,bus=xhci.0,port=1.2"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                pos = data.find(marker, start)
                if pos >= 0:
                    return pos + len(marker)
                if guest.poll() is not None:
                    break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r}; {log}\n" + log.read_text(errors="replace"))

        def monitor(command):
            with selectors.DefaultSelector() as sel:
                sel.register(guest.stdout, selectors.EVENT_READ)
                guest.stdin.write((command + "\n").encode())
                guest.stdin.flush()
                response = b""
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline and sel.select(deadline-time.monotonic()):
                    chunk = guest.stdout.read(4096)
                    if not chunk:
                        break
                    response += chunk
                    if b"(qemu) " in response:
                        if b"Error" in response or b"error" in response:
                            raise RuntimeError(response.decode(errors="replace"))
                        return
            raise RuntimeError(f"QEMU monitor timed out: {command}")

        try:
            offset = wait(b"]$ ")
            time.sleep(3)  # allow USB enumeration to finish
            send_keys(guest, keys("sudo inputcheck\n"))
            offset = wait(b"inputcheck: READY", offset)
            send_keys(guest, ("a",))
            time.sleep(.3)
            monitor("mouse_move 10 12")
            time.sleep(.3)
            monitor("mouse_button 1")
            time.sleep(.3)
            monitor("mouse_button 0")
            offset = wait(b"inputcheck: PASS", offset, timeout=35)
            wait(b"]$ ", offset)
            send_keys(guest, keys("shutdown\n"))
            if guest.wait(timeout=20):
                raise RuntimeError(f"QEMU shutdown failed: {log}")
            print("QEMU USB keyboard and mouse input events PASS", flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--hub", action="store_true")
    args=parser.parse_args()
    exercise(args.build.resolve(),args.hub)
