"""Exercise synchronized subsurfaces and selection FD transfers over Unix sockets."""
import array
import os
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
from host_wayland_desktop import word, string, read_string


class Client:
    def __init__(self, sock):
        self.sock = sock
        sock.settimeout(5)
        self.buf = bytearray()
        self.events = []
        self.fds = []

    def send(self, obj, op, payload=b"", fd=None):
        msg = word(obj, ((len(payload) + 8) << 16) | op) + payload
        if fd is None:
            self.sock.sendall(msg)
        else:
            rights = array.array("i", [fd])
            assert self.sock.sendmsg([msg], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, rights)]) == len(msg)

    def event(self, obj, op):
        while True:
            for i, (ident, opcode, data) in enumerate(self.events):
                if (ident, opcode) == (1, 0):
                    raise AssertionError(f"protocol error {data!r}")
                if (ident, opcode) == (obj, op):
                    return self.events.pop(i)[2]
            data, anc, flags, _ = self.sock.recvmsg(65536, socket.CMSG_SPACE(32 * 4))
            assert data and not flags & socket.MSG_CTRUNC
            for level, kind, value in anc:
                if (level, kind) == (socket.SOL_SOCKET, socket.SCM_RIGHTS):
                    fds = array.array("i")
                    fds.frombytes(value[:len(value) // fds.itemsize * fds.itemsize])
                    self.fds.extend(fds)
            self.buf.extend(data)
            while len(self.buf) >= 8:
                ident, hdr = struct.unpack_from("<II", self.buf)
                size, opcode = hdr >> 16, hdr & 65535
                assert size >= 8 and size % 4 == 0
                if len(self.buf) < size:
                    break
                self.events.append((ident, opcode, bytes(self.buf[8:size])))
                del self.buf[:size]

    def registry(self):
        self.send(1, 1, word(2))
        result = {}
        for _ in range(7):
            data = self.event(2, 0)
            name = struct.unpack_from("<I", data)[0]
            iface, offset = read_string(data, 4)
            version = struct.unpack_from("<I", data, offset)[0]
            result[iface] = (name, version)
        self.globals = result

    def bind(self, name, obj, version=1):
        ident, maximum = self.globals[name]
        assert version <= maximum
        self.send(2, 0, word(ident) + string(name) + word(version, obj))

    def sync(self, ident=90):
        self.send(1, 0, word(ident))
        self.event(ident, 0)

    def close(self):
        self.sock.close()
        for fd in self.fds:
            os.close(fd)


def main():
    pairs = [socket.socketpair() for _ in range(3)]
    ctl, srvctl = pairs[0]
    clients = [Client(pairs[1][0]), Client(pairs[2][0])]
    child_fds = [srvctl.fileno(), pairs[1][1].fileno(), pairs[2][1].fileno()]
    proc = subprocess.Popen([sys.argv[1], *map(str, child_fds)], pass_fds=child_fds,
                            stdout=subprocess.PIPE)
    srvctl.close()
    pairs[1][1].close()
    pairs[2][1].close()
    def command(code, token=0, x=0, y=0, t=0):
        ctl.sendall(struct.pack("<iiiii", code, token, x, y, t))
    def read_exact(n):
        end = time.monotonic() + 5
        result = bytearray()
        while len(result) < n:
            assert select.select([proc.stdout], [], [], max(0, end-time.monotonic()))[0], "missing frame"
            chunk = os.read(proc.stdout.fileno(), n-len(result))
            assert chunk, "server exited"
            result.extend(chunk)
        return bytes(result)
    def frame():
        token, w, h, ox, oy = struct.unpack("<iiiii", read_exact(20))
        pixels = struct.unpack("<" + "I" * (w*h), read_exact(w*h*4))
        return token, w, h, ox, oy, pixels
    def no_frame():
        assert not select.select([proc.stdout], [], [], .08)[0], "unexpected frame"
    try:
        a, b = clients
        for c in clients:
            c.registry()
            c.bind("wl_compositor", 3, 4)
            c.bind("wl_shm", 4)
            c.bind("xdg_wm_base", 5)
            c.bind("wl_seat", 6, 5)
            c.bind("wl_data_device_manager", 7)
            c.send(7, 1, word(8, 6))
        a.bind("wl_subcompositor", 9)
        a.send(3, 0, word(10))  # root
        a.send(5, 2, word(11, 10))
        a.send(11, 1, word(12))
        a.send(10, 6)
        serial = struct.unpack("<I", a.event(11, 0))[0]
        a.send(11, 4, word(serial))
        with tempfile.TemporaryFile() as f:
            # Three 2x2 buffers, each a solid color.
            colors = (0xff112233, 0xffaa0000, 0xff00bb00)
            f.write(b"".join(word(color) * 4 for color in colors))
            f.flush()
            a.send(4, 0, word(13, 48), f.fileno())
            for ident, offset in ((14, 0), (15, 16), (16, 32)):
                a.send(13, 0, word(ident, offset, 2, 2, 8, 1))
            a.send(10, 1, word(14, 0, 0))
            a.send(10, 6)
            assert frame() == (1, 2, 2, 0, 0, (colors[0],)*4)
            a.send(3, 0, word(17))  # child
            a.send(9, 1, word(18, 17, 10))
            a.send(18, 1, struct.pack("<ii", -1, 0))
            a.send(17, 1, word(15, 0, 0))
            a.send(17, 3, word(19))  # child frame callback
            a.send(17, 6)
            a.sync()
            no_frame()  # synchronized child is not visible yet
            assert not any(i == 19 and op == 0 for i, op, _ in a.events)
            a.send(10, 6)
            token, w, h, ox, oy, pixels = frame()
            assert (token, w, h, ox, oy) == (1, 3, 2, 1, 0)
            assert pixels == (colors[1], colors[1], colors[0])*2
            a.event(19, 0)
            # Restack under the root and move only when the parent commits.
            a.send(18, 3, word(10))
            a.send(18, 1, struct.pack("<ii", 0, 0))
            a.sync()
            no_frame()
            a.send(10, 6)
            assert frame() == (1, 2, 2, 0, 0, (colors[0],)*4)
            # Desync applies cached content immediately.
            a.send(17, 1, word(16, 0, 0))
            a.send(17, 6)
            a.sync()
            no_frame()
            a.send(18, 5)
            assert frame() == (1, 2, 2, 0, 0, (colors[0],)*4)
            a.send(18, 2, word(10))
            a.send(10, 6)
            assert frame() == (1, 2, 2, 0, 0, (colors[2],)*4)
            # Child receives pointer events in its own coordinates.
            a.send(6, 0, word(20))
            command(2, 1, 1, 1, 42)
            enter = a.event(20, 0)
            assert struct.unpack("<IIii", enter)[1:] == (17, 256, 256)
            a.send(18, 0)
            assert frame() == (1, 2, 2, 0, 0, (colors[0],)*4)
            a.event(20, 1)
        # Create a second toplevel so keyboard focus can move between clients.
        b.send(3, 0, word(10))
        b.send(5, 2, word(11, 10))
        b.send(11, 1, word(12))
        b.send(10, 6)
        serial = struct.unpack("<I", b.event(11, 0))[0]
        b.send(11, 4, word(serial))
        with tempfile.TemporaryFile() as f:
            f.write(word(0xff123456)); f.flush()
            b.send(4, 0, word(13, 4), f.fileno())
            b.send(13, 0, word(14, 0, 1, 1, 4, 1))
            b.send(10, 1, word(14, 0, 0))
            b.send(10, 6)
            assert frame()[:3] == (2, 1, 1)
        command(1, 1)
        a.send(6, 1, word(21))
        # Keyboard keymap event carries an FD.
        a.event(21, 0)
        while not a.fds:
            a.sync()
        os.close(a.fds.pop(0))
        a.event(21, 1)  # initial keyboard enter
        a.send(7, 0, word(22))
        a.send(22, 0, string("text/plain"))
        command(3, 0, 30, 1, 100)
        serial = struct.unpack("<IIII", a.event(21, 3))[0]
        a.send(8, 1, word(22, serial))
        a.sync()
        command(1, 2)
        offer = struct.unpack("<I", b.event(8, 0))[0]
        assert offer >= 0xff000000
        mime, _ = read_string(b.event(offer, 0))
        assert mime == "text/plain"
        assert struct.unpack("<I", b.event(8, 5))[0] == offer
        rd, wr = os.pipe()
        try:
            b.send(offer, 1, string("text/plain"), wr)
            os.close(wr); wr = -1
            assert read_string(a.event(22, 1))[0] == "text/plain"
            assert a.fds
            fd = a.fds.pop(0)
            os.write(fd, b"clipboard data"); os.close(fd)
            assert os.read(rd, 64) == b"clipboard data"
        finally:
            os.close(rd)
            if wr >= 0: os.close(wr)
        # Losing focus revokes old offers even if the client keeps the object.
        command(1, 1)
        a.event(21, 1)
        rd, wr = os.pipe()
        try:
            b.send(offer, 1, string("text/plain"), wr)
            os.close(wr); wr = -1
            b.sync()
            assert select.select([rd], [], [], 2)[0], "revoked offer retained the fd"
            assert os.read(rd, 1) == b""
            assert not any(i == 22 and op == 1 for i, op, _ in a.events)
        finally:
            os.close(rd)
            if wr >= 0: os.close(wr)
        b.send(offer, 2)
        command(1, 2)
        offer2 = struct.unpack("<I", b.event(8, 0))[0]
        b.event(offer2, 0)
        assert struct.unpack("<I", b.event(8, 5))[0] == offer2
        a.send(22, 1)
        assert struct.unpack("<I", b.event(8, 5))[0] == 0
        b.sync()
        print("Wayland subsurface sync/stack/input and selection FD transfer PASS")
    finally:
        try: command(4)
        except OSError: pass
        ctl.close()
        for c in clients: c.close()
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.terminate(); proc.wait()
        assert proc.returncode == 0


if __name__ == "__main__":
    main()
