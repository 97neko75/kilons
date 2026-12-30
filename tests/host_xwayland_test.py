#!/usr/bin/env python3
"""Run a real rootful Xwayland against the Kilons host Wayland server.

Usage: python3 tests/host_xwayland_test.py --xwayland /path/to/Xwayland
Requires Linux, a C compiler, and Xwayland with -shm and -listenfd support.
The test uses an ephemeral loopback listener and a random X11 cookie.
No X11 Python packages, desktop session, or GPU are required.
"""
import argparse
import os
from pathlib import Path
import select
import shlex
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time


ROOT = Path(__file__).resolve().parents[1]
TIMEOUT = 12


def receive_exact(stream, size):
    result = bytearray()
    while len(result) < size:
        chunk = stream.read(size - len(result))
        if not chunk:
            raise EOFError(f"stream ended with {size - len(result)} bytes missing")
        result.extend(chunk)
    return bytes(result)


class Frames:
    """Drain the server's stdout even while the X11 client waits for replies."""

    def __init__(self, stream):
        self.stream = stream
        self.condition = threading.Condition()
        self.latest = None
        self.count = 0
        self.error = None
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        try:
            while True:
                token, width, height, ox, oy = struct.unpack(
                    "<iiiii", receive_exact(self.stream, 20)
                )
                if not (0 < token < 32 and 0 < width <= 1024 and 0 < height <= 768):
                    raise ValueError(f"invalid frame header {(token, width, height, ox, oy)}")
                pixels = receive_exact(self.stream, width * height * 4)
                with self.condition:
                    self.latest = (token, width, height, ox, oy, pixels)
                    self.count += 1
                    self.condition.notify_all()
        except (EOFError, OSError, ValueError) as error:
            with self.condition:
                self.error = error
                self.condition.notify_all()

    def expect(self, label, points, processes, size=(500, 320)):
        deadline = time.monotonic() + TIMEOUT
        predicate = matching_pixels(points, size)
        with self.condition:
            while True:
                if self.error:
                    raise AssertionError(f"{label}: frame stream failed: {self.error}")
                for name, proc in processes:
                    if proc.poll() is not None:
                        raise AssertionError(f"{label}: {name} exited with {proc.returncode}")
                if self.latest and predicate(self.latest):
                    return self.count
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    shape = self.latest[:5] if self.latest else None
                    mismatches = []
                    if self.latest:
                        for x, y, color in points:
                            actual = frame_pixel(self.latest, x, y)
                            if actual != (0xff000000 | color):
                                mismatches.append((x, y, hex(color),
                                                   hex(actual) if actual is not None else None))
                    raise AssertionError(f"{label}: no matching frame, last={shape}, "
                                         f"count={self.count}, mismatches={mismatches}")
                self.condition.wait(min(remaining, 0.2))


class X11:
    """Small core X11 protocol client using the loopback listener."""

    def __init__(self, address, cookie):
        self.sock = socket.socket(socket.AF_UNIX if isinstance(address,str) else socket.AF_INET,
                                  socket.SOCK_STREAM)
        self.sock.settimeout(TIMEOUT)
        self.sock.connect(address)
        self.seq = 0
        # Little-endian X11 setup with MIT-MAGIC-COOKIE-1 authentication.
        auth = b"MIT-MAGIC-COOKIE-1"
        self.sock.sendall(struct.pack("<BBHHHHH", ord("l"), 0, 11, 0, len(auth), len(cookie), 0)
                          + auth + b"\0" * (-len(auth) % 4) + cookie)
        header = self.read(8)
        body = self.read(struct.unpack_from("<H", header, 6)[0] * 4)
        if header[0] != 1:
            raise AssertionError(f"X11 setup rejected: {body!r}")
        self.base, self.mask = struct.unpack_from("<II", body, 4)
        vendor_len = struct.unpack_from("<H", body, 16)[0]
        if not body[20]:
            raise AssertionError("X11 setup has no screens")
        screen = 32 + ((vendor_len + 3) & ~3) + body[21] * 8
        self.root = struct.unpack_from("<I", body, screen)[0]
        self.width, self.height = struct.unpack_from("<HH", body, screen + 20)
        visual = struct.unpack_from("<I", body, screen + 32)[0]
        self.depth = body[screen + 38]
        depths = body[screen + 39]
        offset = screen + 40
        self.rgb_masks = None
        for _ in range(depths):
            count = struct.unpack_from("<H", body, offset + 2)[0]
            offset += 8
            for _ in range(count):
                ident, kind = struct.unpack_from("<IB", body, offset)
                if ident == visual and kind == 4:
                    self.rgb_masks = struct.unpack_from("<III", body, offset + 8)
                offset += 24
        if not self.rgb_masks or not all(self.rgb_masks):
            raise AssertionError("X11 root visual is not TrueColor")

    def read(self, size):
        data = bytearray()
        while len(data) < size:
            chunk = self.sock.recv(size - len(data))
            if not chunk:
                raise EOFError("X11 connection closed")
            data.extend(chunk)
        return bytes(data)

    def color(self, rgb):
        result = 0
        for value, mask in zip(((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255),
                               self.rgb_masks):
            shift = (mask & -mask).bit_length() - 1
            result |= ((value * (mask >> shift) + 127) // 255 << shift) & mask
        return result

    def request(self, opcode, detail, payload=b""):
        if len(payload) % 4:
            raise ValueError("unaligned X11 request")
        self.seq = (self.seq + 1) & 0xffff
        self.sock.sendall(struct.pack("<BBH", opcode, detail, 1 + len(payload) // 4) + payload)
        return self.seq

    def reply(self, seq):
        while True:
            header = self.read(32)
            kind = header[0] & 0x7f
            received_seq = struct.unpack_from("<H", header, 2)[0]
            if kind == 0:
                resource, minor, major = struct.unpack_from("<IHB", header, 4)
                raise AssertionError(f"X11 error {header[1]}, sequence {received_seq}, "
                                     f"request {major}.{minor}, resource {resource:#x}")
            if kind == 1 or kind == 35:
                extra = self.read(struct.unpack_from("<I", header, 4)[0] * 4)
                if kind == 1:
                    if received_seq != seq:
                        raise AssertionError(f"unexpected X11 reply {received_seq}, expected {seq}")
                    return header + extra
            # Ignore asynchronous events.

    def sync(self):
        self.reply(self.request(43, 0))  # GetInputFocus is a round trip.

    def resource(self, index):
        if index & ~self.mask:
            raise ValueError("X11 resource ID exceeds mask")
        return self.base | index

    def create_window(self, window, x, y, width, height, background):
        # CopyFromParent depth/visual, InputOutput class, CWBackPixel.
        self.request(1, 0, struct.pack("<IIhhHHHHII", window, self.root, x, y, width,
                                     height, 0, 1, 0, 2) + struct.pack("<I", self.color(background)))
        self.request(8, 0, struct.pack("<I", window))  # MapWindow

    def create_gc(self, gc, drawable, color):
        self.request(55, 0, struct.pack("<IIII", gc, drawable, 1 << 2, self.color(color)))

    def foreground(self, gc, color):
        self.request(56, 0, struct.pack("<III", gc, 1 << 2, self.color(color)))

    def fill(self, drawable, gc, x, y, width, height):
        self.request(70, 0, struct.pack("<IIhhHH", drawable, gc, x, y, width, height))

    def configure(self, window, x, y):
        self.request(12, 0, struct.pack("<IHHii", window, 3, 0, x, y))

    def close(self):
        self.sock.close()


def frame_pixel(frame, x, y):
    _, width, height, ox, oy, pixels = frame
    x += ox
    y += oy
    if not (0 <= x < width and 0 <= y < height):
        return None
    return struct.unpack_from("<I", pixels, (y * width + x) * 4)[0]


def matching_pixels(points, size=(500, 320)):
    def matches(frame):
        _, width, height, _, _, _ = frame
        return ((width, height) == size and
                all(frame_pixel(frame, x, y) == (0xff000000 | color)
                    for x, y, color in points))
    return matches


def stop(proc):
    if proc and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3)


def run(xwayland, compiler):
    with tempfile.TemporaryDirectory(prefix="kilons-xwl-") as directory:
        tmp = Path(directory)
        server_binary = tmp / "wayland-server"
        subprocess.run([*shlex.split(compiler), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-D_GNU_SOURCE",
                        str(ROOT / "tests/host_wayland_protocol_server.c"),
                        "-o", str(server_binary)], check=True)
        cookie = os.urandom(16)
        # Xauthority uses network-order 16-bit lengths. The server loads the cookie
        # from this file, and the private client sends it in its setup request.
        fields = (b"", b"", b"MIT-MAGIC-COOKIE-1", cookie)
        (tmp / "auth").write_bytes(struct.pack(">H", 65535) + b"".join(
            struct.pack(">H", len(field)) + field for field in fields))
        (tmp / "auth").chmod(0o600)
        ctl, server_ctl = socket.socketpair()
        wayland, server_wayland = socket.socketpair()
        spare, server_spare = socket.socketpair()
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.bind(("127.0.0.1", 0))
        listener.listen(4)
        address = listener.getsockname()
        server = xwl = client = frames = None
        with (tmp / "server.log").open("wb") as server_log, (tmp / "xwayland.log").open("wb") as xwl_log:
            try:
                fds = (server_ctl.fileno(), server_wayland.fileno(), server_spare.fileno())
                server = subprocess.Popen([str(server_binary), *map(str, fds)],
                                          pass_fds=fds, stdout=subprocess.PIPE, stderr=server_log)
                server_ctl.close()
                server_wayland.close()
                server_spare.close()
                frames = Frames(server.stdout)
                env = os.environ.copy()
                for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_SESSION_TYPE"):
                    env.pop(key, None)
                env.update(WAYLAND_SOCKET=str(wayland.fileno()), XDG_RUNTIME_DIR=str(tmp))
                # -listenfd disables the server's normal listeners and lock files.
                xwl = subprocess.Popen([xwayland, ":0", "-shm", "-geometry", "500x320",
                                        "-br", "-noreset", "-auth", str(tmp / "auth"),
                                        "-listenfd", str(listener.fileno())],
                                       pass_fds=(wayland.fileno(), listener.fileno()),
                                       env=env, stdout=xwl_log, stderr=xwl_log)
                wayland.close()
                listener.close()
                client = X11(address, cookie)
                client.sync()
                processes = (("Xwayland", xwl), ("Wayland server", server))
                background, red, green, blue = 0x182838, 0xd04030, 0x27b05a, 0x3060d0
                window, gc = client.resource(1), client.resource(2)
                client.create_window(window, 40, 35, 180, 100, background)
                client.create_gc(gc, window, red)
                client.fill(window, gc, 10, 12, 50, 30)
                client.foreground(gc, green)
                client.fill(window, gc, 75, 20, 65, 50)
                client.sync()
                first = [(42, 37, background), (49, 47, background), (50, 47, red),
                         (99, 76, red), (100, 76, background), (115, 55, green),
                         (179, 104, green), (180, 104, background), (205, 120, background)]
                frames.expect("initial X11 drawing", first, processes)
                client.foreground(gc, blue)
                client.fill(window, gc, 10, 12, 50, 30)
                client.sync()
                second = [(42, 37, background), (50, 47, blue), (99, 76, blue),
                          (100, 76, background), (115, 55, green), (179, 104, green),
                          (180, 104, background), (205, 120, background)]
                frames.expect("repainted X11 drawing", second, processes)
                client.configure(window, 250, 150)
                client.sync()
                moved = [(51, 48, 0x000000), (252, 152, background), (261, 163, blue),
                         (325, 170, green), (389, 218, green), (415, 235, background)]
                frames.expect("moved X11 window", moved, processes)
                ctl.sendall(struct.pack("<iiiii", 4, 0, 0, 0, 0))
                if server.wait(timeout=3) != 0:
                    raise AssertionError(f"Wayland server exited with {server.returncode}")
                print(f"Xwayland host integration PASS — {frames.count} committed frames, "
                      f"{client.width}x{client.height}, drawing/repaint/move pixel checks")
            except Exception:
                for name in ("server.log", "xwayland.log"):
                    content = (tmp / name).read_text(errors="replace")
                    if content:
                        print(f"--- {name} ---\n{content[-6000:]}", flush=True)
                raise
            finally:
                if client:
                    client.close()
                stop(xwl)
                if server and server.poll() is None:
                    try:
                        ctl.sendall(struct.pack("<iiiii", 4, 0, 0, 0, 0))
                        server.wait(timeout=3)
                    except (OSError, subprocess.TimeoutExpired):
                        stop(server)
                if frames:
                    frames.thread.join(timeout=2)
                if server and server.stdout:
                    server.stdout.close()
                for sock in (ctl, server_ctl, wayland, server_wayland, spare, server_spare, listener):
                    sock.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = os.environ.get("XWAYLAND") or shutil.which("Xwayland")
    parser.add_argument("--xwayland", default=default, help="Xwayland executable (or set XWAYLAND)")
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"), help="host C compiler")
    args = parser.parse_args()
    if not args.xwayland:
        parser.error("Xwayland not found; pass --xwayland or set XWAYLAND")
    run(args.xwayland, args.cc)


if __name__ == "__main__":
    main()
