#!/usr/bin/env python3
"""Boot disposable RAM/AHCI/NVMe roots and verify writes across reboot."""
from guest_markers import find_marker
import argparse
import pathlib
import shutil
import subprocess
import tempfile
import time
from qemu_core_test import send_keys

def keys(text):
    special = {" ": "spc", "/": "slash", ".": "dot", ">": "shift-dot",
               "$": "shift-4", "?": "shift-slash",
               "-": "minus", "_": "shift-minus", "\n": "ret"}
    return tuple(special.get(c, c) for c in text)

def boot(build, kind, disk, verify=False):
    iso = build / ("kilons.iso" if kind in ("ram", "ata-ro") else f"kilons-{kind}.iso")
    logs = build / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=f"storage-{kind}-", suffix=".log",
                                     dir=logs, delete=False) as f:
        log = pathlib.Path(f.name)
    print(f"{kind}: {log}", flush=True)
    args = ["qemu-system-x86_64", "-m", "512M", "-boot", "d", "-cdrom", str(iso), "-no-reboot",
            "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio"]
    if kind == "ata-ro":
        args += ["-drive", f"file={disk},format=raw,if=ide,index=0,media=disk"]
    elif kind in ("ahci", "ahci-part", "ahci-ro"):
        args += ["-device", "ich9-ahci,id=ahci", "-drive", f"file={disk},format=raw,if=none,id=storage",
                 "-device", "ide-hd,drive=storage,bus=ahci.0"]
    elif kind in ("nvme", "nvme-part", "nvme-ro"):
        args += ["-drive", f"file={disk},format=raw,if=none,id=storage",
                 "-device", "nvme,drive=storage,serial=KILONS_TEST"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, offset=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes()
                pos = find_marker(data, marker, offset)
                if pos >= 0:
                    return pos
                if guest.poll() is not None or b"kilons: ERROR" in data:
                    break
                time.sleep(.1)
            raise RuntimeError(f"missing {marker!r} in {log}\n" + log.read_text(errors="replace"))
        try:
            if kind == "ram":
                wait(b"Advanced options for kilons")
                send_keys(guest, ("down", "ret", "down", "down", "down", "ret"))
                wait(b"writable volatile KILOFS root mounted from RAM overlay")
            elif kind == "ata-ro":
                wait(b"ATA PIO disk registered (read-only)")
            elif kind.endswith("-ro"):
                wait(b"read-only KILOFS root mounted from selected controller")
            else:
                wait(b"persistent KILOFS root mounted from selected controller")
            off = wait(b"pksh$ ")
            send_keys(guest, keys("lsblk\n"))
            off = wait(b"NAME           BYTES        ACCESS TABLE PART UUID", off)
            off = wait(b"pksh$ ", off)
            # Detailed partition metadata requires access to the raw device.
            send_keys(guest, keys("sudo lsblk\n"))
            off = wait(b"NAME           BYTES        ACCESS TABLE PART UUID", off)
            if kind in ("ahci-ro", "nvme-ro"):
                off = wait(b" ro GPT 1 ", off)
                off = wait(b"pksh$ ", off)
                send_keys(guest, keys("test -w /var/tmp\n"))
                off = wait(b"pksh$ ", off)
                send_keys(guest, keys("echo $?\n"))
                off = wait(b"\n1\r\npksh$ ", off)
                send_keys(guest, keys("test -r /var/tmp\n"))
                off = wait(b"pksh$ ", off)
                send_keys(guest, keys("echo $?\n"))
                wait(b"\n0\r\npksh$ ", off)
                send_keys(guest, keys("shutdown\n"))
                guest.wait(timeout=20)
                if guest.returncode:
                    raise RuntimeError(f"QEMU exited {guest.returncode}: {log}")
                return
            if kind == "ata-ro":
                # disk0 is the Limine module; the IDE disk is registered next.
                off = wait(b"/dev/disk1", off)
                off = wait(b" ro ", off)
                off = wait(b"pksh$ ", off)
                send_keys(guest, keys("shutdown\n"))
                guest.wait(timeout=20)
                if guest.returncode:
                    raise RuntimeError(f"QEMU exited {guest.returncode}: {log}")
                return
            off = wait(b"pksh$ ", off)
            if not verify:
                send_keys(guest, keys("echo saved > /var/tmp/storage-check\n"))
                off = wait(b"pksh$ ", off)
            send_keys(guest, keys("cat /var/tmp/storage-check\n"))
            off = wait(b"\nsaved\r\npksh$ ", off)
            send_keys(guest, keys("shutdown\n"))
            guest.wait(timeout=20)
            if guest.returncode:
                raise RuntimeError(f"QEMU exited {guest.returncode}: {log}")
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()

def partition_image(root, disk, gpt):
    """Use the same image builder exposed to users."""
    tool = pathlib.Path(__file__).resolve().parents[1] / "tools/make-disk-image.py"
    subprocess.run([str(tool), str(root), str(disk), "--table", "gpt" if gpt else "mbr"],
                   check=True, stdout=subprocess.DEVNULL)

def extract_partition(disk, root, size):
    with disk.open("rb") as source, root.open("wb") as out:
        source.seek(2048*512)
        remaining = size
        while remaining:
            data = source.read(min(1024*1024, remaining))
            if not data: raise RuntimeError("short partition")
            out.write(data); remaining -= len(data)

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build"))
    p.add_argument("--kind", choices=("ram", "ata-ro", "ahci", "nvme", "ahci-part", "nvme-part",
                                     "ahci-ro", "nvme-ro", "all"), default="all")
    a = p.parse_args()
    build = a.build.resolve()
    for kind in ("ram", "ata-ro", "ahci", "nvme", "ahci-part", "nvme-part",
                 "ahci-ro", "nvme-ro") if a.kind == "all" else (a.kind,):
        with tempfile.TemporaryDirectory(prefix=f"kilons-{kind}-") as tmp:
            disk = pathlib.Path(tmp) / "disk.kilofs"
            root = build / "rootfs.kilofs"
            if kind.endswith(("-part", "-ro")) and kind != "ata-ro":
                partition_image(root, disk, kind in ("nvme-part", "ahci-ro", "nvme-ro"))
            else:
                shutil.copyfile(root, disk)
            boot(build, kind, disk)
            if kind not in ("ram", "ata-ro", "ahci-ro", "nvme-ro"):
                boot(build, kind, disk, verify=True)
                check = disk
                if kind.endswith("-part"):
                    check = pathlib.Path(tmp) / "partition.kilofs"
                    extract_partition(disk, check, root.stat().st_size)
                subprocess.run([str(build / "fsck.kilofs"), str(check)], check=True)
        print(f"{kind} guest {'read-only discovery' if kind in ('ata-ro','ahci-ro','nvme-ro') else 'write and remount' if kind != 'ram' else 'write'} PASS", flush=True)

if __name__ == "__main__":
    main()
