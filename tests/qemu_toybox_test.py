#!/usr/bin/env python3
"""Exercise the installed Toybox binary and applet links in a booted guest."""
from guest_markers import find_marker
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

from qemu_core_test import send_keys


def keys(text):
    special = {" ": "spc", "/": "slash", "-": "minus", "|": "shift-backslash"}
    return tuple(special.get(c, c) for c in text) + ("ret",)


def exercise(iso):
    log_dir = iso.resolve().parent / "guest-logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="toybox-", suffix=".log", dir=log_dir,
                                     delete=False) as out:
        log = Path(out.name)
    print(f"Toybox guest serial log: {log}", flush=True)
    args = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "256M", "-no-reboot",
            "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          bufsize=0) as guest:
        def wait_for(marker, offset=0, timeout=90):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                data = log.read_bytes()
                found = find_marker(data, marker, offset)
                if found >= 0:
                    return found
                if guest.poll() is not None or b"CPU exception" in data[offset:]:
                    break
                time.sleep(0.1)
            raise RuntimeError(f"Missing {marker!r}; log: {log}\n" +
                               log.read_text(errors="replace"))
        try:
            offset = wait_for(b"pks$ ")
            for command, output in (
                ("toybox", b"\r\nyes\r\npks$ "),
                ("toybox echo hello", b"\r\nhello\r\npks$ "),
                ("toybox uname", b"\r\nkilons\r\npks$ "),
                ("toybox basename /a/b", b"\r\nb\r\npks$ "),
                ("/usr/toybox/bin/dirname /a/b", b"\r\n/a\r\npks$ "),
                ("echo hello | toybox base64", b"\r\naGVsbG8K\r\npks$ "),
            ):
                send_keys(guest, keys(command))
                offset = wait_for(output, offset)
            print("Toybox installed binary, applet link and pipe PASS", flush=True)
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
    parser.add_argument("iso", type=Path)
    exercise(parser.parse_args().iso)
