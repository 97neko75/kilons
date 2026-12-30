"""Test standard Wayland FD passing over a real Unix socket pair."""
import array
import os
import socket
import struct
import subprocess
import sys
import tempfile
from host_wayland_desktop import read_string, string, word


def main():
    client, server = socket.socketpair()
    process = subprocess.Popen([sys.argv[1], str(server.fileno())],
                               pass_fds=(server.fileno(),))
    server.close()
    client.settimeout(5)
    pending = bytearray()
    events = []
    fds = []

    def send(obj, op, data=b"", fd=None):
        message = word(obj, ((len(data) + 8) << 16) | op) + data
        if fd is None:
            client.sendall(message)
        else:
            rights = array.array("i", [fd])
            assert client.sendmsg([message], [(socket.SOL_SOCKET,
                socket.SCM_RIGHTS, rights)]) == len(message)

    def event(obj, op):
        while True:
            for i, (ident, opcode, data) in enumerate(events):
                assert (ident, opcode) != (1, 0), f"protocol error: {data!r}"
                if (ident, opcode) == (obj, op):
                    events.pop(i)
                    return data
            data, ancillary, flags, _ = client.recvmsg(65536, socket.CMSG_SPACE(32 * 4))
            assert data and not flags & socket.MSG_CTRUNC
            for level, kind, value in ancillary:
                if (level, kind) == (socket.SOL_SOCKET, socket.SCM_RIGHTS):
                    received = array.array("i")
                    received.frombytes(value[:len(value) // received.itemsize * received.itemsize])
                    fds.extend(received)
            pending.extend(data)
            while len(pending) >= 8:
                ident, header = struct.unpack_from("<II", pending)
                size, opcode = header >> 16, header & 65535
                assert size >= 8 and size % 4 == 0
                if len(pending) < size:
                    break
                events.append((ident, opcode, bytes(pending[8:size])))
                del pending[:size]

    try:
        send(1, 1, word(2))
        globals_ = {}
        for _ in range(7):
            data = event(2, 0)
            name = struct.unpack_from("<I", data)[0]
            iface, offset = read_string(data, 4)
            version = struct.unpack_from("<I", data, offset)[0]
            globals_[iface] = (name, version)
        assert "kilons_fd_manager_v1" not in globals_

        def bind(iface, obj, version):
            name, maximum = globals_[iface]
            assert version <= maximum
            send(2, 0, word(name) + string(iface) + word(version, obj))

        bind("wl_shm", 10, 1)
        bind("wl_seat", 11, 5)
        send(11, 1, word(12))  # get_keyboard
        data = event(12, 0)  # keymap carries a real descriptor
        fmt, size = struct.unpack("<II", data)
        assert fmt == 1 and size > 0 and fds
        fd = fds.pop(0)
        try:
            keymap = os.read(fd, size)
            assert len(keymap) == size and b"xkb_keymap" in keymap
        finally:
            os.close(fd)

        with tempfile.TemporaryFile() as image:
            image.write(word(0xff223344) * 16)
            image.flush()
            send(10, 0, word(13, 64), image.fileno())  # create_pool
            send(13, 0, word(14, 0, 4, 4, 16, 0))     # create_buffer
            send(13, 1)                                # destroy pool
            send(14, 0)                                # destroy buffer
            send(1, 0, word(15))                        # sync
            event(15, 0)
        print("Wayland SCM_RIGHTS keymap and shared buffer PASS")
    finally:
        for fd in fds:
            os.close(fd)
        client.close()
        try:
            process.wait(timeout=6)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait()
        assert process.returncode == 0


if __name__ == "__main__":
    main()
