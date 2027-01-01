"""Exercise native Qt Widgets, keyboard input and clipboard in a kilons guest."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=Path)
    image = parser.parse_args().iso.resolve()
    logs = image.parent / "guest-logs"
    logs.mkdir(exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="qt-guest-", suffix=".log", dir=logs, delete=False) as f:
        log = Path(f.name)
    print(f"Qt guest log: {log}", flush=True)
    command = ["qemu-system-x86_64", "-cdrom", str(image), "-m", "1024M",
               "-no-reboot", "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio"]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait_for(marker, timeout=180):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                if marker in data:
                    return
                if (b"QT_GUEST_LAUNCHER FAIL" in data or b"QT_KILONS_GUEST FAIL" in data
                        or guest.poll() is not None):
                    break
                time.sleep(.2)
            raise RuntimeError(f"Qt guest missing {marker!r}; {log}\n{log.read_text(errors='replace')}")

        try:
            wait_for(b"QT_KILONS_INPUT_READY")
            send_keys(guest, tuple("kilons"))
            wait_for(b"QT_KILONS_INPUT_TYPED", 30)
            send_keys(guest, ("ctrl-a", "ctrl-c", "backspace"))
            wait_for(b"QT_KILONS_INPUT_CLEARED", 30)
            send_keys(guest, ("ctrl-v",))
            for marker in (b"kdesktop: window created kilons Qt Widgets",
                           b"kdesktop: first client tile presented",
                           b"QT_KILONS_GUEST PASS", b"QT_GUEST_LAUNCHER PASS"):
                wait_for(marker, 30)
            print("Native Qt Widgets / fonts / keyboard / clipboard / presentation PASS")
        finally:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()


if __name__ == "__main__":
    main()
