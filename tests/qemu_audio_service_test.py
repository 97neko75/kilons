"""Run the audio service against QEMU's AC97 device in the kilons guest."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

from guest_markers import find_marker
from qemu_core_test import send_keys


def main():
    p = argparse.ArgumentParser()
    p.add_argument("iso", type=Path)
    iso = p.parse_args().iso.resolve()
    logs = iso.parent / "guest-logs"
    logs.mkdir(exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="audio-", suffix=".log", dir=logs, delete=False) as f:
        log = Path(f.name)
    print(f"Audio guest log: {log}", flush=True)
    args = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M", "-no-reboot",
            "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
            "-audiodev", "driver=none,id=audio0", "-device", "AC97,audiodev=audio0"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos >= 0:
                    return pos
                if guest.poll() is not None or b"CPU exception" in data or b"audiocheck: FAIL" in data:
                    break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r}; {log}\n{log.read_text(errors='replace')}")
        try:
            pos = wait(b"pksh$ ")
            send_keys(guest, (*"audiocheck", "ret"))
            wait(b"audiocheck: device, concurrent streams and master volume PASS", pos, 90)
            print("AC97 guest audio service / concurrent playback / volume PASS")
        finally:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()


if __name__ == "__main__":
    main()
