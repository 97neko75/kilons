"""Exercise the service using a file in place of the OSS output device."""
import os
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import time


def message(sock, op, arg=0):
    sock.sendall(struct.pack("<4sIII", b"KAS1", op, arg, 0))
    data = b""
    while len(data) < 16:
        chunk = sock.recv(16 - len(data))
        if not chunk:
            raise AssertionError("short response")
        data += chunk
    magic, reply, error, status = struct.unpack("<4sIII", data)
    assert (magic, reply) == (b"KAS1", 128)
    return error, status


def main(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        device, path = root / "pcm", root / "audio.sock"
        device.touch()
        with socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        env = dict(os.environ, KILONS_AUDIO_TEST_PORT=str(port))
        with subprocess.Popen([binary, "-d", str(device), "-s", str(path)], env=env) as proc:
            try:
                def connect():
                    s = socket.socket(socket.AF_INET)
                    s.settimeout(3)
                    s.connect(("127.0.0.1", port))
                    return s
                for _ in range(100):
                    if proc.poll() is not None:
                        raise AssertionError("service exited")
                    try:
                        with connect():
                            break
                    except ConnectionRefusedError:
                        time.sleep(.02)
                else:
                    raise AssertionError("service did not listen")
                with connect() as s:
                    error, status = message(s, 3, 60)
                    assert not error and status & 65535 == 60
                with connect() as s:
                    error, _ = message(s, 3, 201)
                    assert error != 0
                with connect() as s:
                    error, status = message(s, 1, 100)
                    assert not error and status >> 16 == 1
                    s.sendall(struct.pack("<hh", 10000, -10000) * 100)
                    s.shutdown(socket.SHUT_WR)
                    for _ in range(100):
                        if device.stat().st_size >= 400:
                            break
                        time.sleep(.02)
                data = device.read_bytes()
                assert len(data) == 400 and data == struct.pack("<hh", 6000, -6000) * 100
                for _ in range(20):
                    with connect() as s:
                        error, _ = message(s, 1, 100)
                        assert not error
                        s.shutdown(socket.SHUT_WR)
                    time.sleep(.01)
            finally:
                proc.terminate()
                proc.wait(timeout=5)
        assert not path.exists()
    print("Audio service protocol, output, volume and cleanup PASS")


if __name__ == "__main__":
    main(sys.argv[1])
