"""Exercise two different PCI NIC drivers and independent DHCP routes in a guest."""
import argparse
import pathlib
import subprocess
import tempfile
import time

from qemu_core_test import send_keys
from guest_markers import find_marker
from qemu_network_test import keys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=pathlib.Path)
    args = parser.parse_args()
    iso = args.iso.resolve()
    directory = iso.parent / "guest-logs"
    directory.mkdir(exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="multinet-", suffix=".log", dir=directory, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"Multi-NIC guest log: {log}", flush=True)
    cmd = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M", "-no-reboot",
           "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
           "-netdev", "user,id=n0,net=10.0.2.0/24", "-device", "e1000,netdev=n0,mac=52:54:00:12:34:01",
           "-netdev", "user,id=n1,net=10.0.3.0/24", "-device", "pcnet,netdev=n1,mac=52:54:00:12:34:02"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                at = find_marker(data, marker, start)
                if at >= 0:
                    return at
                if guest.poll() is not None or b"CPU exception" in data:
                    break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r}, log {log}\n{log.read_text(errors='replace')}")

        try:
            pos = wait(b"pksh$ ")
            deadline = time.monotonic() + 75
            while True:
                send_keys(guest, keys("ip addr"))
                end = wait(b"pksh$ ", pos)
                segment = log.read_bytes()[pos:end]
                if b"10.0.2.15/24" in segment and b"10.0.3.15/24" in segment:
                    break
                pos = end
                if time.monotonic() >= deadline:
                    raise RuntimeError(f"Both DHCP leases did not bind: {log}\n{segment!r}")
                time.sleep(1)
            send_keys(guest, keys("ip route"))
            pos = wait(b"default via 10.0.2.2", end)
            pos = wait(b"pksh$ ", pos)
            send_keys(guest, keys("ping -c 1 10.0.3.2"))
            wait(b"1 transmitted, 1 received", pos)
            pos = wait(b"pksh$ ", pos)
            send_keys(guest, keys("netifcheck 2"))
            wait(b"netifcheck: interface names, addresses and masks PASS", pos)
            print("Two NICs, DHCP, routing, gateway and POSIX interface enumeration PASS")
        finally:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()


if __name__ == "__main__":
    main()
