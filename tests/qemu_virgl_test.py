"""Exercise the guest virgl driver with a QEMU OpenGL display.

Requires a QEMU build with virtio-vga-gl and a working host OpenGL display.
Run with a graphical session, or use xvfb-run with Mesa software rendering.
"""
from guest_markers import find_marker
import argparse
import pathlib
import subprocess
import tempfile
import time

from qemu_core_test import send_keys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=pathlib.Path)
    parser.add_argument("--display", default="gtk,gl=on")
    parser.add_argument("--timeout", type=int, default=90)
    args = parser.parse_args()
    logs = args.iso.resolve().parent / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="virgl-", suffix=".log", dir=logs, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"Guest serial log: {log}", flush=True)
    command = ["qemu-system-x86_64", "-cdrom", str(args.iso), "-m", "512M",
               "-vga", "none", "-device", "virtio-vga-gl", "-display", args.display,
               "-serial", f"file:{log}", "-monitor", "stdio", "-no-reboot"]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          bufsize=0) as guest:
        def wait_for(marker, start=0):
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                index = find_marker(data, marker, start)
                if index >= 0:
                    return index
                if guest.poll() is not None:
                    break
                if b"virgl: " in data or b"CPU exception" in data or b"kernel panic" in data:
                    break
                time.sleep(0.1)
            raise RuntimeError(f"Missing {marker!r} in {log}\n" +
                               log.read_text(errors="replace"))
        try:
            pos = wait_for(b"kilons: virtio GPU virgl available")
            pos = wait_for(b"pksh$ ", pos)
            send_keys(guest, (*"gpu3d", "ret"))
            pos = wait_for(b"virgl 3D triangle readback PASS", pos)
            pos = wait_for(b"pksh$ ", pos)
            send_keys(guest, (*"glestest", "ret"))
            pos = wait_for(b"kilons GLES GLSL texture readback PASS", pos)
            wait_for(b"pksh$ ", pos)
            print("QEMU virtio-gpu virgl guest: PASS", flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()


if __name__ == "__main__":
    main()
