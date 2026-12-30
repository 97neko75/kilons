"""Test the desktop's Xwayland launcher, authenticated X11, resize and close."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile
import time
from host_xwayland_test import Frames, X11, ROOT, stop


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xwayland", default=os.environ.get("XWAYLAND") or shutil.which("Xwayland"))
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    args = parser.parse_args()
    if not args.xwayland:
        parser.error("Xwayland not found")
    with tempfile.TemporaryDirectory(prefix="kilons-xwl-session-") as tmp:
        tmp = Path(tmp)
        cookie = os.urandom(16)
        (tmp / "cookie").write_bytes(cookie)
        (tmp / "cookie").chmod(0o600)
        display = next((n for n in range(99, 79, -1)
                        if not Path(f"/tmp/.X11-unix/X{n}").exists()
                        and not Path(f"/tmp/.X{n}-lock").exists()), None)
        if display is None:
            raise RuntimeError("No free X11 display in the test range")
        exe = tmp / "server"
        subprocess.run([*shlex.split(args.cc), "-D_GNU_SOURCE", "-std=c11", "-O2",
                        "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/host_xwayland_session_server.c"),
                        str(ROOT / "system/gui/xwayland_wm.c"),
                        str(ROOT / "system/gui/xwayland_session.c"),
                        str(ROOT / "tests/host_xwayland_listener.c"),
                        "-Wl,--wrap=socket,--wrap=bind,--wrap=unlink", "-o", str(exe)], check=True)
        server = client = frames = None
        with (tmp / "server.log").open("wb") as log:
            try:
                server = subprocess.Popen([str(exe), args.xwayland, str(tmp / "cookie"),
                                           str(tmp), str(display)], stdin=subprocess.PIPE,
                                          stdout=subprocess.PIPE, stderr=log)
                frames = Frames(server.stdout)
                sock = f"/tmp/.X11-unix/X{display}"
                deadline = time.monotonic() + 15
                while not (tmp / f"Xauthority-{display}").exists():
                    if server.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("Xwayland launcher did not start")
                    time.sleep(.05)
                while True:
                    try:
                        client = X11(("127.0.0.1", 6000 + display), cookie)
                        break
                    except ConnectionRefusedError:
                        if server.poll() is not None or time.monotonic() > deadline:
                            raise RuntimeError("Xwayland listener did not start")
                        time.sleep(.05)
                win = client.resource(1)
                def atom(name):
                    raw = name.encode()
                    return struct.unpack_from("<I", client.reply(client.request(
                        16, 0, struct.pack("<HH", len(raw), 0) + raw + b"\0" * (-len(raw) % 4))), 8)[0]
                protocols, delete = atom("WM_PROTOCOLS"), atom("WM_DELETE_WINDOW")
                client.create_window(win, 30, 30, 180, 100, 0x182838)
                client.request(18, 0, struct.pack("<IIIB3xI", win, protocols, 4, 32, 1)
                               + struct.pack("<I", delete))
                client.sync()
                procs = (("desktop Xwayland session", server),)
                frames.expect("mapped", [(2, 2, 0x182838)], procs, (180, 100))
                server.stdin.write(b"R"); server.stdin.flush()
                frames.expect("resized", [(2, 2, 0x182838)], procs, (200, 110))
                # Discard earlier events before asking the WM to close.
                client.sync()
                server.stdin.write(b"C"); server.stdin.flush()
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    event = client.read(32)
                    if (event[0] & 127) == 33 and struct.unpack_from("<I", event, 12)[0] == delete:
                        break
                else:
                    raise AssertionError("WM_DELETE_WINDOW not received")
                server.stdin.write(b"Q"); server.stdin.flush()
                if server.wait(timeout=10):
                    raise RuntimeError("Xwayland session failed during shutdown")
                if (tmp / f"Xauthority-{display}").exists():
                    raise AssertionError("session files were not removed")
                print("Xwayland launcher, authentication, resize, close and cleanup PASS")
            except Exception:
                print((tmp / "server.log").read_text(errors="replace"))
                raise
            finally:
                if client:
                    client.close()
                stop(server)
                if frames:
                    frames.thread.join(timeout=2)
                if server and server.stdout:
                    server.stdout.close()


if __name__ == "__main__":
    main()
