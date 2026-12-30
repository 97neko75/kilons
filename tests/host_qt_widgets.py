"""Drive real Qt Widgets through the kilons QPA plugin and hosted desktop."""
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time


HEADER = struct.Struct("<IIiiiiI")
MAGIC = 0x4B473031
WIDTH, HEIGHT = 640, 480
EVENT = struct.Struct("<QHHi")


def reserve_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise AssertionError("clipboard connection closed early")
        data.extend(chunk)
    return bytes(data)


def clipboard(port, text=None):
    payload = b"" if text is None else text.encode("utf-8")
    with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
        sock.sendall(HEADER.pack(MAGIC, 9 if text is None else 19, 0, 0, 0, 0, len(payload)) + payload)
        magic, kind, generation, _, _, _, size = HEADER.unpack(read_exact(sock, HEADER.size))
        assert magic == MAGIC and kind == 21 and size <= 4096, "invalid clipboard reply"
        return read_exact(sock, size).decode("utf-8"), generation


def marker_position(framebuffer, color):
    # A 40-pixel-wide solid swatch is painted by the Qt widget.
    pixel = struct.pack("<I", color)
    start = 0
    while True:
        pos = framebuffer.find(pixel * 40, start)
        if pos < 0:
            return None
        if pos % 4 == 0 and (pos // 4) % WIDTH <= WIDTH - 40:
            return (pos // 4) % WIDTH, (pos // 4) // WIDTH
        start = pos + 1


def has_edit_ink(framebuffer, x, y, width, height):
    # Ignore the border and inspect the left side of the white QLineEdit.
    assert 0 <= x < x + width <= WIDTH and 0 <= y < y + height <= HEIGHT
    dark = 0
    for row in range(y + 4, y + height - 4):
        for col in range(x + 6, x + min(width - 6, 100)):
            offset = (row * WIDTH + col) * 4
            if max(framebuffer[offset:offset + 3]) < 100:
                dark += 1
    return dark >= 40


def main():
    if len(sys.argv) != 4:
        raise SystemExit("usage: host_qt_widgets.py DESKTOP DEMO PLATFORM_PLUGIN_DIR")
    desktop_bin, demo_bin, plugin_dir = (Path(arg).resolve() for arg in sys.argv[1:4])
    with tempfile.TemporaryDirectory(prefix="kilons-qt-") as tmp:
        root = Path(tmp)
        fb, fifo, desktop_log, qt_log = (root / name for name in ("fb", "input", "desktop.log", "qt.log"))
        with fb.open("wb") as stream:
            stream.truncate(WIDTH * HEIGHT * 4)
        os.mkfifo(fifo, 0o600)
        device = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
        port, wayland_port = reserve_port(), reserve_port()
        while wayland_port == port:
            wayland_port = reserve_port()
        env = dict(os.environ)
        for key in ("QT_PLUGIN_PATH", "QT_SCREEN_SCALE_FACTORS", "QT_DEBUG_PLUGINS",
                    "QT_QPA_PLATFORMTHEME", "QT_FONT_DPI", "QT_USE_PHYSICAL_DPI",
                    "QT_SCALE_FACTOR_ROUNDING_POLICY", "QT_DEVICE_PIXEL_RATIO",
                    "QT_ENABLE_HIGHDPI_SCALING", "QT_QPA_GENERIC_PLUGINS"):
            env.pop(key, None)
        env.update(KILONS_TEST_FB=str(fb), KILONS_TEST_INPUT=str(fifo),
                   KILONS_TEST_SOCKET=str(root / "socket"), KILONS_TEST_PORT=str(port),
                   KILONS_TEST_RUNTIME=str(root), KILONS_TEST_WAYLAND_PORT=str(wayland_port),
                   QT_QPA_PLATFORM="kilons", QT_QPA_PLATFORM_PLUGIN_PATH=str(plugin_dir),
                   QT_SCALE_FACTOR="1", QT_AUTO_SCREEN_SCALE_FACTOR="0", QT_STYLE_OVERRIDE="Fusion")
        desktop = demo = None
        pointer = [WIDTH // 2, HEIGHT // 2]

        def event(kind, code, value):
            os.write(device, EVENT.pack(0, kind, code, value))

        def key(code, value):
            event(1, code, value)

        def tap(code):
            key(code, 1)
            key(code, 0)

        def move(x, y):
            assert 0 <= x < WIDTH and 0 <= y < HEIGHT, (x, y)
            if x != pointer[0]:
                event(2, 0, x - pointer[0])
            if y != pointer[1]:
                event(2, 1, y - pointer[1])
            pointer[:] = x, y

        def click(x, y):
            move(x, y)
            event(1, 0x110, 1)
            event(1, 0x110, 0)

        def wait_for(check, description):
            deadline = time.monotonic() + 12
            while time.monotonic() < deadline:
                result = check()
                if result:
                    return result
                if desktop is not None and desktop.poll() is not None:
                    break
                if demo is not None and demo.poll() is not None:
                    break
                time.sleep(0.03)
            raise AssertionError(f"timed out waiting for {description}")

        def swatch(color):
            return marker_position(fb.read_bytes(), color)

        try:
            with desktop_log.open("wb") as output, qt_log.open("wb") as qt_output:
                desktop = subprocess.Popen([desktop_bin], env=env, stdout=output, stderr=subprocess.STDOUT)
                wait_for(lambda: any(fb.read_bytes()[:1024]), "desktop framebuffer")
                demo = subprocess.Popen([demo_bin, "--self-test"], env=env, stdout=qt_output,
                                        stderr=subprocess.STDOUT)

                def ready():
                    for line in qt_log.read_text(errors="replace").splitlines():
                        if line.startswith("QT_HOST_READY "):
                            return json.loads(line[len("QT_HOST_READY "):])
                    return None

                positions = wait_for(ready, "Qt Widgets startup")
                assert positions["fontFamilies"] > 0, "Qt found no fonts"
                marker = wait_for(lambda: swatch(0x13579B), "initial Qt backing-store pixels")
                origin = (marker[0] - positions["marker"]["x"], marker[1] - positions["marker"]["y"])

                def at(name):
                    return origin[0] + positions[name]["x"], origin[1] + positions[name]["y"]

                click(*at("button"))
                wait_for(lambda: swatch(0x17C964), "button click and repaint")
                click(*at("edit"))
                key(42, 1)
                tap(37)  # K
                key(42, 0)
                for code in (23, 38, 24, 49, 31):  # ilons
                    tap(code)
                wait_for(lambda: swatch(0xFA8C16), "keyboard text and repaint")
                rect = positions["editRect"]
                wait_for(lambda: has_edit_ink(fb.read_bytes(), origin[0] + rect["x"],
                                              origin[1] + rect["y"], rect["width"], rect["height"]),
                         "Qt text glyphs in the framebuffer")
                click(*at("copy"))
                wait_for(lambda: swatch(0x00C2D1), "copy and repaint")
                value, generation = clipboard(port)
                assert value == "Kilons", f"unexpected compositor clipboard {value!r}"
                _, new_generation = clipboard(port, "from host ✓")
                assert new_generation != generation, "clipboard generation did not advance"
                wait_for(lambda: b"QT_HOST_CLIPBOARD_CHANGED" in qt_log.read_bytes(),
                         "Qt clipboard change notification")
                click(*at("paste"))
                wait_for(lambda: swatch(0x9B4DE0), "paste and repaint")

                # Drag the compositor's bottom-right resize grip.
                right = origin[0] + positions["width"]
                bottom = origin[1] + positions["height"]
                move(right - 5, bottom - 5)
                event(1, 0x110, 1)
                move(right + 19, bottom + 13)
                event(1, 0x110, 0)
                wait_for(lambda: swatch(0xE83E8C), "compositor resize and Qt repaint")

                key(56, 1)
                tap(62)  # Alt+F4 sends a close event from the desktop.
                key(56, 0)
                status = demo.wait(timeout=12)
                assert status == 0 and b"QT_HOST_RESULT PASS" in qt_log.read_bytes(), f"Qt exit {status}"

                key(29, 1)
                key(56, 1)
                tap(1)
                key(56, 0)
                key(29, 0)
                status = desktop.wait(timeout=12)
                assert status == 0, f"desktop exit {status}"
                print("Qt 6 Widgets / kilons QPA hosted desktop integration PASS")
        except Exception:
            for path in (desktop_log, qt_log):
                if path.exists():
                    print(f"--- {path.name} ---\n{path.read_text(errors='replace')[-8000:]}", file=sys.stderr)
            raise
        finally:
            for process in (demo, desktop):
                if process is not None and process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
            os.close(device)


if __name__ == "__main__":
    main()
