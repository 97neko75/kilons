"""Install and upgrade a source ebuild inside an isolated kilons guest."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time
from qemu_core_test import send_keys
from guest_markers import find_marker, PROMPT
import re

def main():
    p = argparse.ArgumentParser()
    p.add_argument("iso", type=Path)
    p.add_argument("--timeout", type=int, default=1200, help="guest build timeout in seconds")
    args = p.parse_args()
    with tempfile.NamedTemporaryFile(prefix="portage-", suffix=".log",
                                     dir=args.iso.resolve().parent, delete=False) as f:
        log = Path(f.name)
    print("Serial log:", log, flush=True)
    cmd = ["qemu-system-x86_64", "-cpu", "max", "-m", "1024M", "-no-reboot",
           "-cdrom", str(args.iso.resolve()), "-display", "none", "-serial",
           "file:" + str(log), "-monitor", "stdio"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, timeout=180, start=0, fail_on_prompt=False):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                data = log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos >= 0:
                    return pos
                if fail_on_prompt and re.search(PROMPT, data[start:]):
                    break
                if guest.poll() is not None or b"CPU exception" in data:
                    break
                time.sleep(.2)
            raise RuntimeError(f"Missing {marker!r}, see {log}\n" +
                               log.read_text(errors="replace")[-12000:])
        try:
            wait(b"Booting automatically in")
            time.sleep(.6)
            # Portage maintains a running-system package database even with --root.
            # Boot the writable RAM overlay for this isolated test.
            send_keys(guest, ("down", "ret", "down", "down", "down", "ret"))
            wait(b"writable volatile KILOFS root mounted from RAM overlay")
            wait(b"]$ ")
            mapping = {"/": "slash", " ": "spc", ".": "dot", "-": "minus"}
            keys = [mapping.get(c, c) for c in "sudo /bin/bash /usr/share/kilons/portage-smoke.sh"]
            send_keys(guest, keys + ["ret"])
            pos = wait(b"sudo /bin/bash /usr/share/kilons/portage-smoke.sh", timeout=30)
            wait(b"portage-guest: install and upgrade PASS", args.timeout, pos, True)
            print("Native Portage source install and upgrade PASS", flush=True)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try: guest.wait(timeout=3)
                except subprocess.TimeoutExpired: guest.kill(); guest.wait()

if __name__ == "__main__":
    main()
