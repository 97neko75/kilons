"""Exercise the real desktop, terminal and clients with temporary host devices."""
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from host_wayland_desktop import exercise_wayland


def main():
    apps = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="kg-test-") as tmp:
        root = Path(tmp)
        fb, fifo, sock, log, result, mixer = (root / n for n in ("fb", "input", "socket", "log", "result", "mixer"))
        with fb.open("wb") as f:
            f.truncate(640 * 480 * 4)
        os.mkfifo(fifo, 0o600)
        device = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
        # The host shim maps Unix sockets to this ephemeral loopback port.
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
            with socket.socket() as wayland_reservation:
                wayland_reservation.bind(("127.0.0.1", 0))
                wayland_port = wayland_reservation.getsockname()[1]
        env = dict(os.environ, KILONS_TEST_FB=str(fb), KILONS_TEST_INPUT=str(fifo),
                   KILONS_TEST_SOCKET=str(sock), KILONS_TEST_PORT=str(port),
                   KILONS_TEST_RUNTIME=str(root), KILONS_TEST_WAYLAND_PORT=str(wayland_port),
                   KILONS_TEST_MIXER=str(mixer))
        with log.open("wb") as output:
            desktop = subprocess.Popen([apps / "kdesktop"], env=env, stdout=output,
                                       stderr=output, start_new_session=True)
            try:
                def wait_for(predicate, label):
                    deadline = time.monotonic() + 20
                    while time.monotonic() < deadline:
                        if predicate():
                            return
                        if desktop.poll() is not None:
                            break
                        time.sleep(.04)
                    raise RuntimeError(f"Timed out: {label}\n{log.read_text(errors='replace')}")

                def key(code, value):
                    os.write(device, struct.pack("<QHHi", 0, 1, code, value))

                def tap(code):
                    key(code, 1)
                    key(code, 0)

                def event(kind, code, value):
                    os.write(device, struct.pack("<QHHi", 0, kind, code, value))

                plain = "1234567890-=qwertyuiop[]asdfghjkl;'\x60\\zxcvbnm,./ "
                codes = [*range(2, 14), *range(16, 28), *range(30, 42), 43,
                         *range(44, 54), 57]
                mapping = dict(zip(plain, codes))
                shifted = dict(zip('!@#$%^&*()_+{}:"~|<>?', "1234567890-=[];'\x60\\,./"))

                def type_text(text):
                    for char in text:
                        if char == "\n":
                            tap(28)
                        elif char in mapping:
                            tap(mapping[char])
                        else:
                            base = char.lower() if "A" <= char <= "Z" else shifted[char]
                            key(42, 1)
                            tap(mapping[base])
                            key(42, 0)

                wait_for(lambda: b"first client tile presented" in log.read_bytes(), "terminal frame")
                assert any(fb.read_bytes()[:256]), "empty framebuffer"
                type_text(f"echo guiok > {result}\n")
                wait_for(lambda: result.exists() and result.read_bytes() == b"guiok\n", "terminal command")
                tap(125)  # Open the application menu.
                tap(108)  # Terminal -> Files
                tap(28)
                wait_for(lambda: b"window created Files" in log.read_bytes(), "file browser")
                tap(125)
                tap(108)  # Terminal -> Files
                tap(108)  # Files -> Demo
                tap(28)
                wait_for(lambda: b"window created Graphics demo" in log.read_bytes(), "demo window")
                # The third window starts at (106, 121). Click its button.
                event(2, 0, -164)
                event(2, 1, 51)
                event(1, 0x110, 1)
                event(1, 0x110, 0)
                wait_for(lambda: b"test: demo clicked" in log.read_bytes(), "demo mouse click")
                tap(125)
                tap(108)
                tap(108)
                tap(108)  # Sound settings
                tap(28)
                wait_for(lambda: b"window created Sound" in log.read_bytes(), "sound settings")
                tap(106)  # Increase left channel from 75 to 80.
                wait_for(lambda: mixer.exists() and mixer.read_bytes() == struct.pack("<i", 80 | 75 << 8),
                         "sound volume")
                tap(50)  # Mute and restore.
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 0), "mute")
                tap(50)
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 80 | 75 << 8), "unmute")
                tap(108)  # Select PCM and adjust its left channel.
                tap(106)
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 80 | 75 << 8), "PCM")
                tap(105)
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 75 | 75 << 8), "PCM decrease")
                tap(108)  # Select the recording gain.
                tap(106)
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 80 | 75 << 8), "record gain")
                tap(31)  # S switches the input from microphone to line.
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 1 << 6), "line input")
                tap(31)
                wait_for(lambda: mixer.read_bytes() == struct.pack("<i", 1 << 7), "microphone input")
                key(56, 1)
                tap(62)
                key(56, 0)
                subprocess.run([apps / "clipboard-test"], env=env, check=True, timeout=20)
                exercise_wayland(wayland_port, fb, key, event, (156, 291))
                key(29, 1)
                key(56, 1)
                tap(1)
                key(56, 0)
                key(29, 0)
                status = desktop.wait(timeout=10)
                assert status == 0, f"desktop exit {status}\n{log.read_text(errors='replace')}"
                assert not sock.exists(), "socket not removed on logout"
                print("Desktop / terminal / files / mouse / sound settings / logout integration PASS")
            finally:
                try:
                    os.killpg(desktop.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                desktop.wait()
                os.close(device)


if __name__ == "__main__":
    main()
