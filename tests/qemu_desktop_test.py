"""Boot the Limine desktop entry and exercise its keyboard and logout path."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import time

from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=Path)
    iso = parser.parse_args().iso.resolve()
    header = (Path(__file__).resolve().parents[1] /
              "kernel/include/kilons/version.h").read_text()
    version = re.search(r'^#define KILONS_VERSION_STRING "([^"]+)"$', header, re.M)[1]
    logs = iso.parent / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="desktop-", suffix=".log",
                                     dir=logs, delete=False) as output:
        log = Path(output.name)
    print(f"Desktop serial log: {log}", flush=True)
    args = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M",
            "-no-reboot", "-display", "none", "-serial", f"file:{log}",
            "-monitor", "stdio"]
    errors = (b"kdesktop: setup failed", b"kdesktop: framebuffer seek failed",
              b"kdesktop: framebuffer write failed", b"CPU exception", b"kilons: ERROR",
              b"init: console session failed", b"regression FAIL")
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          bufsize=0) as guest:
        def wait_for(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                if any(error in data for error in errors) or guest.poll() is not None:
                    break
                found = data.find(marker, start)
                if found >= 0:
                    return found + len(marker)
                time.sleep(.1)
            raise RuntimeError(f"Desktop did not reach {marker!r}; log: {log}\n"
                               + log.read_text(errors="replace"))
        try:
            wait_for(b"Advanced options for kilons")
            send_keys(guest, ("down", "ret", "down", "down", "ret"))
            offset = wait_for(f"kilons {version}: amd64 long mode entered".encode())
            offset = wait_for(b"kdesktop: first client tile presented", offset)
            send_keys(guest, ("a", "ret"))
            offset = wait_for(b"kdesktop: keyboard input received", offset)
            send_keys(guest, ("ctrl-alt-esc",))
            wait_for(b"pks$ ", offset)
            print("QEMU desktop framebuffer, keyboard and logout PASS", flush=True)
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
