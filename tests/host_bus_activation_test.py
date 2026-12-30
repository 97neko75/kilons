"""Verify service discovery, startup, queued routing and failure replies."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0, str(Path(__file__).parent))
from host_session_bus_test import Client, body_string


def main(bus_bin, service_bin):
    with tempfile.TemporaryDirectory(prefix="kilons-bus-activation-") as tmp:
        services = Path(tmp) / "dbus-1/services"
        services.mkdir(parents=True)
        (services / "org.kilons.Activated.service").write_text(
            "[D-BUS Service]\nName=org.kilons.Activated\nExec=" + service_bin + "\n")
        (services / "org.kilons.Broken.service").write_text(
            "[D-BUS Service]\nName=org.kilons.Broken\nExec=/nonexistent/kilons-service\n")
        with socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
        env = dict(os.environ, XDG_DATA_HOME=tmp, XDG_DATA_DIRS=tmp,
                   KILONS_DBUS_TEST_PORT=str(port))
        bus = subprocess.Popen([bus_bin, str(port)], env=env)
        client = None
        try:
            for _ in range(100):
                try:
                    client = Client(port)
                    break
                except ConnectionRefusedError:
                    time.sleep(.02)
            assert client
            names = client.call("ListActivatableNames")
            assert names[0] == 2 and b"org.kilons.Activated" in names[3]
            seq = client.send(1, [(1, "o", "/test"), (2, "s", "org.kilons.Example"),
                                  (3, "s", "Ping"), (6, "s", "org.kilons.Activated")])
            reply = client.receive(lambda m: m[0] in (2, 3) and m[2].get(5) == seq)
            assert reply[0] == 2 and body_string(reply[3]) == "activated", reply
            result = client.call("StartServiceByName", "su", ("org.kilons.Activated", 0))
            assert result[0] == 2 and struct.unpack_from("<I", result[3])[0] == 2
            result = client.call("StartServiceByName", "su", ("org.kilons.Broken", 0))
            assert result[0] == 3 and result[2][4] == "org.freedesktop.DBus.Error.Spawn.ExecFailed"
            print("D-Bus service discovery, activation, queued calls and failure PASS")
        finally:
            if client:
                client.close()
            bus.terminate()
            bus.wait(timeout=5)


if __name__ == "__main__":
    main(*sys.argv[1:])
