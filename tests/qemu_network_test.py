"""Exercise the installed network tools with an emulated e1000 and loopback."""
import argparse
import pathlib
import subprocess
import tempfile
import time

from qemu_core_test import send_keys
from guest_markers import find_marker


def keys(words):
    special = {" ": "spc", "-": "minus", ".": "dot", "/": "slash"}
    return [special.get(c, c) for c in words] + ["ret"]


def exercise(iso, ethernet, external_dns=False):
    directory = iso.parent / "guest-logs"
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="network-", suffix=".log",
                                     dir=directory, delete=False) as output:
        log = pathlib.Path(output.name)
    print(f"Network guest log: {log}", flush=True)
    args = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M",
            "-no-reboot", "-display", "none", "-serial", f"file:{log}",
            "-monitor", "stdio"]
    if ethernet:
        args += ["-netdev", "user,id=net0", "-device", "e1000,netdev=net0"]
    else:
        args += ["-nic", "none"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          bufsize=0) as guest:
        def wait_for(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                index = find_marker(data, marker, start)
                if index >= 0:
                    return index
                if guest.poll() is not None or b"CPU exception" in data:
                    break
                time.sleep(0.1)
            raise RuntimeError(f"Missing {marker!r}; log: {log}\n" +
                               log.read_text(errors="replace"))

        def command(text, marker, start):
            send_keys(guest, keys(text))
            return wait_for(marker, start)

        try:
            pos = wait_for(b"pksh$ ")
            pos = command("ping -c 1 127.0.0.1", b"1 transmitted, 1 received", pos)
            pos = wait_for(b"pksh$ ", pos)
            pos = command("nslookup localhost", b"Address: 127.0.0.1", pos)
            pos = wait_for(b"pksh$ ", pos)
            if ethernet:
                deadline = time.monotonic() + 60
                while True:
                    send_keys(guest, keys("ip addr"))
                    start = pos
                    pos = wait_for(b"1: lo:", pos)
                    pos = wait_for(b"dhcp ", pos)
                    pos = wait_for(b"\n", pos)
                    pos = wait_for(b"pksh$ ", pos)
                    data = log.read_bytes()[start:pos]
                    if b"inet 10.0.2.15/24" in data and b"dhcp bound" in data:
                        break
                    if time.monotonic() >= deadline:
                        raise RuntimeError(f"DHCP did not bind; log: {log}")
                    time.sleep(1)
                if external_dns:
                    pos = command("nslookup example.com", b"Address: ", pos)
                    pos = wait_for(b"pksh$ ", pos)
                pos = command("ip route", b"default via 10.0.2.2", pos)
                pos = wait_for(b"pksh$ ", pos)
            else:
                pos = command("ip link", b"1: lo:", pos)
                pos = wait_for(b"pksh$ ", pos)
            print(f"Network guest {'e1000/DHCP' if ethernet else 'loopback only'} PASS")
        finally:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=pathlib.Path)
    parser.add_argument("--external-dns", action="store_true", help="also query example.com through the host network")
    args = parser.parse_args()
    for ethernet in (False, True):
        exercise(args.iso.resolve(), ethernet, args.external_dns)
