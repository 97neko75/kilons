#!/usr/bin/env python3
"""Boot a kilons ISO and exercise vi through the emulated PS/2 keyboard."""
import argparse
import pathlib
import subprocess
import tempfile
import time

from guest_markers import find_marker
from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=pathlib.Path)
    args = parser.parse_args()
    logs = args.iso.resolve().parent / "guest-logs"
    logs.mkdir(exist_ok=True, parents=True)
    with tempfile.NamedTemporaryFile(prefix="vi-", suffix=".log", dir=logs, delete=False) as f:
        log = pathlib.Path(f.name)
    print("Guest serial log:", log, flush=True)
    guest = subprocess.Popen([
        "qemu-system-x86_64", "-cdrom", str(args.iso), "-m", "512M", "-no-reboot",
        "-display", "none", "-serial", "file:" + str(log), "-monitor", "stdio"
    ], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    def wait(marker, offset=0, timeout=60):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            data = log.read_bytes()
            end = find_marker(data, marker, offset)
            if end >= 0:
                return end
            if guest.poll() is not None or b"CPU exception" in data:
                break
            time.sleep(.1)
        raise RuntimeError(f"Missing {marker!r}; log: {log}\n{log.read_bytes()[-1500:]!r}")

    def type_text(text):
        special = {" ": "spc", "/": "slash", ".": "dot", "-": "minus", ":": "shift-semicolon",
                   "%": "shift-5", "!": "shift-1", "\n": "ret"}
        keys = [special.get(c, c if c.islower() or c.isdigit() else "shift-" + c.lower())
                for c in text]
        send_keys(guest, keys)

    try:
        offset = wait(b"pksh$ ")
        type_text("vi /tmp/vi-test\n")
        offset = wait(b'"/tmp/vi-test" [New]', offset)
        type_text("ihello world")
        send_keys(guest, ["esc"])
        type_text(":wq\n")
        offset = wait(b"pksh$ ", offset)
        type_text("cat /tmp/vi-test\n")
        offset = wait(b"\nhello world\r\n", offset)
        offset = wait(b"pksh$ ", offset)
        type_text("vi /tmp/vi-test\n")
        offset = wait(b"\x1b[2Khello world", offset)
        type_text(":%s/hello/HELLO/\n")
        send_keys(guest, ["u", "ctrl-r"])
        type_text(":wq\n")
        offset = wait(b"pksh$ ", offset)
        type_text("cat /tmp/vi-test\n")
        offset = wait(b"\nHELLO world\r\n", offset)
        print("QEMU vi create, edit, undo/redo, save and read PASS")
    finally:
        guest.terminate()
        try:
            guest.wait(timeout=5)
        except subprocess.TimeoutExpired:
            guest.kill()
            guest.wait()


if __name__ == "__main__":
    main()
