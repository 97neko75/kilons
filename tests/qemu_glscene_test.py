"""Boot the desktop with virgl, launch glscene and inspect the display."""
from guest_markers import find_marker
import argparse
import pathlib
import selectors
import subprocess
import tempfile
import time
from qemu_core_test import send_keys


def ppm_pixels(raw):
    """Read a P6 image, including optional comments in its header."""
    import re
    token = re.compile(rb"(?:\s|#[^\r\n]*[\r\n])*([^\s#]+)")
    fields = []
    pos = 0
    for _ in range(4):
        match = token.match(raw, pos)
        if not match:
            raise AssertionError("Invalid PPM header")
        fields.append(match.group(1))
        pos = match.end()
    if fields[0] != b"P6" or fields[3] != b"255" or pos >= len(raw):
        raise AssertionError("Expected an 8-bit P6 image")
    if not raw[pos:pos+1].isspace():
        raise AssertionError("Invalid PPM separator")
    pixels = raw[pos + (2 if raw[pos:pos+2] == b"\r\n" else 1):]
    if len(pixels) != int(fields[1]) * int(fields[2]) * 3:
        raise AssertionError("Invalid PPM pixel data")
    return pixels


def monitor_command(guest, command):
    guest.stdin.write(command.encode() + b"\n")
    guest.stdin.flush()
    data = bytearray()
    deadline = time.monotonic() + 10
    with selectors.DefaultSelector() as events:
        events.register(guest.stdout, selectors.EVENT_READ)
        while time.monotonic() < deadline:
            if not events.select(max(0, deadline - time.monotonic())):
                break
            chunk = guest.stdout.read(4096)
            if not chunk:
                break
            data.extend(chunk)
            if b"(qemu) " in data:
                if b"Error" in data or b"error" in data:
                    raise RuntimeError(data.decode(errors="replace"))
                return
    raise RuntimeError("QEMU monitor timed out")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=pathlib.Path)
    parser.add_argument("--display", default="gtk,gl=on")
    args = parser.parse_args()
    logs = args.iso.resolve().parent / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="glscene-", suffix=".log", dir=logs, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"Desktop serial log: {log}", flush=True)
    command = ["qemu-system-x86_64", "-cdrom", str(args.iso), "-m", "512M",
               "-vga", "none", "-device", "virtio-vga-gl", "-display", args.display,
               "-serial", f"file:{log}", "-monitor", "stdio", "-no-reboot"]
    with tempfile.TemporaryDirectory(prefix="kilons-scene-") as tmp:
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              bufsize=0) as guest:
            def wait_for(marker, offset=0):
                deadline = time.monotonic() + 90
                while time.monotonic() < deadline:
                    data = log.read_bytes()
                    pos = find_marker(data, marker, offset)
                    if pos >= 0:
                        return pos
                    if guest.poll() is not None or any(x in data for x in (
                            b"CPU exception", b"kernel panic", b"glscene: GPU rendering failed",
                            b"glscene: Shader", b"glscene: Enable virtio")):
                        break
                    time.sleep(.1)
                raise RuntimeError(log.read_text(errors="replace"))
            try:
                wait_for(b"Advanced options for kilons")
                send_keys(guest, ("down", "ret", "down", "down", "ret"))
                pos = wait_for(b"kilons: virtio GPU virgl available")
                pos = wait_for(b"kdesktop: first client tile presented", pos)
                # The desktop terminal uses pksh over pipes, so its banner is
                # presented on the framebuffer rather than the serial port.
                time.sleep(2)
                send_keys(guest, (*"glscene", "ret"))
                pos = wait_for(b"kdesktop: 3D scene frame received", pos)
                send_keys(guest, ("spc",))
                time.sleep(1)
                screenshot = pathlib.Path(tmp) / "screen.ppm"
                try:
                    monitor_command(guest, f"screendump {screenshot}")
                except RuntimeError as exc:
                    if "no surface" not in str(exc):
                        raise
                    # GTK GL scanouts do not expose a QEMU software surface.
                    # Capture the X11 display when the monitor cannot do so.
                    subprocess.run(["import", "-window", "root", "-depth", "8",
                                    "ppm:" + str(screenshot)],
                                   check=True, timeout=15)
                # The cube has six saturated colors.
                rgb = ppm_pixels(screenshot.read_bytes())
                colors = [(240,90,65),(55,175,230),(120,85,220),
                          (60,210,145),(235,170,55),(230,95,155)]
                counts = [sum(1 for i in range(0,len(rgb)-2,3)
                              if all(abs(rgb[i+j]-c[j]) <= 2 for j in range(3)))
                          for c in colors]
                if sum(n >= 100 for n in counts) < 2:
                    raise AssertionError(f"3D face colors missing in screenshot: {counts}")
                print("QEMU desktop GLSL 3D scene, input and screenshot PASS", flush=True)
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
