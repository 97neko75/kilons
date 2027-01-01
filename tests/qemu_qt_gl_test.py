"""Run the native Qt OpenGL ES smoke program on a QEMU virgl device."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--display", default="gtk,gl=on")
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    image = args.iso.resolve()
    logs = image.parent / "guest-logs"
    logs.mkdir(exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="qt-gl-guest-", suffix=".log",
                                     dir=logs, delete=False) as f:
        log = Path(f.name)
    print(f"Qt OpenGL guest log: {log}", flush=True)
    command = ["qemu-system-x86_64", "-cdrom", str(image), "-m", "1024M",
               "-vga", "none", "-device", "virtio-vga-gl", "-display", args.display,
               "-serial", f"file:{log}", "-monitor", "none", "-no-reboot"]
    with subprocess.Popen(command) as guest:
        try:
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                markers = (b"kilons: virtio GPU virgl available",
                           b"kdesktop: window created kilons Qt 3D",
                           b"kdesktop: first client tile presented",
                           b"QT_KILONS_GL_GUEST PASS", b"QT_GUEST_LAUNCHER PASS")
                if all(marker in data for marker in markers):
                    print("Native Qt OpenGL ES / virgl / FBO guest: PASS", flush=True)
                    return
                if (guest.poll() is not None or any(marker in data for marker in (
                        b"QT_KILONS_GL_GUEST FAIL", b"QT_GUEST_LAUNCHER FAIL",
                        b"Cannot create kilons OpenGL context", b"kernel panic",
                        b"CPU exception"))):
                    break
                time.sleep(.2)
            raise RuntimeError(f"Qt OpenGL guest failed; {log}\n{log.read_text(errors='replace')}")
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
