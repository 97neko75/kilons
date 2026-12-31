"""Boot real QEMU guests with e1000 and PCnet against a local IPv6 peer."""
import argparse
import pathlib
import shutil
import subprocess
import tempfile
import time

from ipv6_ethernet_peer import IPv6Peer
from qemu_core_test import send_keys
from guest_markers import find_marker


def keys(command):
    special = {" ": "spc", "-": "minus", ".": "dot", "/": "slash", ":": "shift-semicolon"}
    return [special.get(c, c) for c in command] + ["ret"]


def exercise(iso, model):
    logdir = iso.parent / "guest-logs"
    logdir.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=f"ipv6-{model}-", suffix=".log",
                                     dir=logdir, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"{model}: {log}", flush=True)
    peer = IPv6Peer(drop_first=True).start()
    args = ["qemu-system-x86_64", "-cdrom", str(iso), "-m", "512M", "-no-reboot",
            "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
            "-netdev", f"socket,id=net0,connect=127.0.0.1:{peer.port}",
            "-device", f"{model},netdev=net0"]
    guest = None
    try:
        guest = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

        def wait(marker, start=0, timeout=90):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                data = log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos >= 0:
                    return pos
                if peer.error or guest.poll() is not None or b"CPU exception" in data:
                    break
                time.sleep(.1)
            raise RuntimeError(f"missing {marker!r}; peer={peer.error}; log={log}\n"
                               + log.read_text(errors="replace"))

        def run(command, marker, pos):
            send_keys(guest, keys(command))
            found = wait(marker, pos)
            return wait(b"pksh$ ", found)

        pos = wait(b"pksh$ ")
        # Wait for DAD and a router advertisement, then inspect actual guest state.
        deadline = time.monotonic() + 45
        while True:
            send_keys(guest, keys("ip -6 addr"))
            end = wait(b"pksh$ ", pos)
            data = log.read_bytes()[pos:end]
            pos = end
            if b"inet6 fd42:6b69:6c6f:" in data and b"preferred" in data:
                break
            if time.monotonic() >= deadline:
                raise RuntimeError(f"SLAAC failed: {log}")
            time.sleep(1)
        pos = run("ping -6 -c 1 fd42:6b69:6c6f::2", b"1 transmitted, 1 received", pos)
        pos = run("netprobe udp fd42:6b69:6c6f::2 7777", b"netprobe: udp IPv6 PASS", pos)
        pos = run("netprobe tcp fd42:6b69:6c6f::2 7777", b"netprobe: tcp IPv6 PASS", pos)
        if not peer.dropped:
            raise RuntimeError("TCP loss injection did not run")
        pos = run("ip -6 neigh", b"fd42:6b69:6c6f::2 dev eth0 lladdr", pos)
        send_keys(guest, keys("ip link set dev eth0 down"))
        end = wait(b"pksh$ ", pos)
        pos = run("ip link", b"BROADCAST,DOWN", end)
        send_keys(guest, keys("ip link set dev eth0 up"))
        pos = wait(b"pksh$ ", pos)
        print(f"{model}: SLAAC, ND, ICMPv6, UDP, TCP loss/retry, link control PASS", flush=True)
    finally:
        if guest is not None:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()
        peer.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("iso", type=pathlib.Path)
    parser.add_argument("--model", choices=("e1000", "pcnet"), action="append")
    args = parser.parse_args()
    if not shutil.which("qemu-system-x86_64"):
        raise SystemExit("qemu-system-x86_64 is required for guest tests")
    for model in args.model or ("e1000", "pcnet"):
        exercise(args.iso.resolve(), model)
