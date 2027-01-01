"""Verify upstream libdbus and dbus-daemon on a kilons guest."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import time

from guest_markers import PROMPT, find_marker
from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=Path)
    parser.add_argument("--qt", action="store_true", help="test QtDBus as well")
    args = parser.parse_args()
    iso = args.iso.resolve()
    with tempfile.NamedTemporaryFile(prefix="native-dbus-", suffix=".log",
                                     dir=iso.parent, delete=False) as output:
        log = Path(output.name)
    print("Serial log:", log, flush=True)
    cmd = ["qemu-system-x86_64", "-cpu", "max", "-m", "768M", "-no-reboot",
           "-cdrom", str(iso), "-display", "none", "-serial", f"file:{log}",
           "-monitor", "stdio"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, start=0, timeout=120, fail_on_prompt=False):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos >= 0:
                    return pos
                if (guest.poll() is not None or b"CPU exception" in data or
                        (fail_on_prompt and re.search(PROMPT, data[start:]))):
                    break
                time.sleep(.2)
            raise RuntimeError(f"Missing {marker!r}; {log}\n" +
                               log.read_text(errors="replace")[-12000:])
        try:
            wait(b"Advanced options for kilons")
            send_keys(guest, ("ret",))
            wait(b"]$ ")
            send_keys(guest, ("slash", *"bin", "slash", *"native", "minus",
                              *"dbus", "minus", *"check", "ret"))
            pos = wait(b"/bin/native-dbus-check", timeout=30)
            wait(b"native-dbus-check: upstream daemon, authentication and GetId PASS",
                 pos, fail_on_prompt=True)
            print("Native D-Bus guest PASS", flush=True)
            if args.qt:
                send_keys(guest, ("slash", *"bin", "slash", *"qt", "minus", *"dbus",
                                  "minus", *"check", "ret"))
                pos = wait(b"/bin/qt-dbus-check", timeout=30)
                wait(b"qt-dbus-check: native QtDBus GetId PASS", pos, fail_on_prompt=True)
                print("Native QtDBus guest PASS", flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()


if __name__ == "__main__":
    main()
