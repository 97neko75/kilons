"""Check DNS resolution and cache against an isolated Ethernet peer."""
import argparse
import pathlib
import subprocess
import tempfile
import time

from guest_markers import find_marker
from ipv4_dns_peer import DNSPeer
from qemu_core_test import send_keys
from qemu_network_test import keys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=pathlib.Path)
    args = parser.parse_args()
    iso = args.iso.resolve()
    logdir = iso.parent / "guest-logs"
    logdir.mkdir(exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="dns-", suffix=".log", dir=logdir, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"DNS guest log: {log}", flush=True)
    peer = DNSPeer().start()
    guest = None
    try:
        cmd = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M", "-no-reboot",
               "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
               "-netdev", f"socket,id=n0,connect=127.0.0.1:{peer.port}",
               "-device", "e1000,netdev=n0,mac=52:54:00:12:34:56"]
        guest = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

        def wait(marker, start=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos >= 0:
                    return pos
                if peer.error or guest.poll() is not None:
                    break
                time.sleep(0.1)
            raise RuntimeError(f"Missing {marker!r}; peer={peer.error}; log={log}\n" +
                               log.read_text(errors="replace"))

        pos = wait(b"pksh$ ")
        send_keys(guest, keys("ip set 192.0.2.2/24 gateway 192.0.2.1 dns 192.0.2.1"))
        pos = wait(b"pksh$ ", pos)
        for _ in range(2):
            send_keys(guest, keys("nslookup example.test"))
            pos = wait(b"Address: 203.0.113.7", pos)
            pos = wait(b"pksh$ ", pos)
        if peer.queries != 1:
            raise RuntimeError(f"Expected one DNS query after cache hit, got {peer.queries}")
        print("Isolated DNS resolution and TTL cache PASS")
    finally:
        if guest:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()
        peer.close()


if __name__ == "__main__":
    main()
