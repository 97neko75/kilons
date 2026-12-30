"""Exercise Desktop Entry D-Bus activation with a real bus and application."""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
from host_session_bus_test import Client, align


def string_at(data, pos):
    pos = align(pos, 4)
    n, = struct.unpack_from("<I", data, pos)
    return data[pos+4:pos+4+n].decode(), pos+5+n


def main(bus_bin, activation_bin):
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        port = reserve.getsockname()[1]
    env = dict(os.environ, KILONS_DBUS_TEST_PORT=str(port))
    bus = subprocess.Popen([bus_bin, str(port)])
    app = None
    try:
        for _ in range(100):
            try:
                app = Client(port)
                break
            except ConnectionRefusedError:
                time.sleep(.02)
        assert app
        assert struct.unpack_from("<I", app.call("RequestName", "su", ("org.kilons.Example", 0))[3])[0] == 1
        for args, method, signature in (
            ([], "Activate", "a{sv}"),
            (["/tmp/a b#c", "https://example.org/a"], "Open", "asa{sv}"),
        ):
            p = subprocess.Popen([activation_bin, "org.kilons.Example.desktop", *args], env=env)
            try:
                m = app.receive(lambda m: m[0] == 1 and m[2].get(3) == method)
                assert m[2][1] == "/org/kilons/Example" and m[2][8] == signature, m
                data = m[3]
                if method == "Open":
                    n, = struct.unpack_from("<I", data)
                    pos, urls = 4, []
                    while pos < 4+n:
                        url, pos = string_at(data, pos)
                        urls.append(url)
                    assert urls == ["file:///tmp/a%20b%23c", "https://example.org/a"], urls
                    pos = align(pos, 4)
                else:
                    pos = 0
                size, = struct.unpack_from("<I", data, pos)
                assert size == 0
                app.send(2, [(5, "u", m[1]), (6, "s", m[2][7])])
                assert p.wait(timeout=4) == 0
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
        with tempfile.TemporaryDirectory(prefix="kilons-activation-") as tmp:
            entry = Path(tmp) / "org.kilons.Example.desktop"
            entry.write_text("[Desktop Entry]\nType=Application\nName=Example\n"
                             "DBusActivatable=true\nExec=/bin/echo fallback\n")
            p = subprocess.Popen([activation_bin, "--launch", str(entry), entry.name],
                                 env=env, stdout=subprocess.PIPE)
            m = app.receive(lambda m: m[0] == 1 and m[2].get(3) == "Activate")
            app.send(2, [(5, "u", m[1]), (6, "s", m[2][7])])
            output, _ = p.communicate(timeout=4)
            assert p.returncode == 0 and not output
            entry = Path(tmp) / "org.kilons.Missing.desktop"
            entry.write_text("[Desktop Entry]\nType=Application\nName=Missing\n"
                             "DBusActivatable=true\nExec=/bin/echo fallback\n")
            p = subprocess.run([activation_bin, "--launch", str(entry), entry.name],
                               env=env, capture_output=True, timeout=4)
            assert p.returncode == 0 and p.stdout.strip() == b"fallback", p
        print("Desktop Entry D-Bus Activate/Open, URI encoding and replies PASS")
    finally:
        if app:
            app.close()
        bus.terminate()
        bus.wait(timeout=5)


if __name__ == "__main__":
    main(*sys.argv[1:])
