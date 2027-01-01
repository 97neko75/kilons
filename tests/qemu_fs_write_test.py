#!/usr/bin/env python3
"""Write and remount disposable FAT32/exFAT images in QEMU."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from make_fs_write_fixtures import fat32, exfat
from qemu_core_test import send_keys
from qemu_storage_test import keys


def boot(iso, disk, kind, verify, log):
    args = ["qemu-system-x86_64", "-m", "512M", "-cdrom", str(iso), "-boot", "d",
            "-no-reboot", "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio",
            "-device", "ich9-ahci,id=ahci", "-drive", f"file={disk},format=raw,if=none,id=media",
            "-device", "ide-hd,drive=media,bus=ahci.0"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
        def wait(marker, offset=0, timeout=90):
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = log.read_bytes() if log.exists() else b""
                pos = data.find(marker, offset)
                if pos >= 0:
                    return pos + len(marker)
                if guest.poll() is not None or b"kilons: ERROR" in data:
                    break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r}: {log}\n" + data.decode(errors="replace"))
        try:
            offset = wait(b"]$ ")
            for command in ("sudo mkdir /tmp/testfs\n",
                            f"sudo mount -t {kind} /dev/disk0 /tmp/testfs\n"):
                send_keys(guest, keys(command))
                offset = wait(b"]$ ", offset)
            command = "sudo fswritecheck /tmp/testfs" + (" verify" if verify else "") + "\n"
            send_keys(guest, keys(command))
            marker = (b"fswritecheck: remount verification PASS" if verify else
                      b"fswritecheck: create/write/truncate/rename/directory PASS")
            offset = wait(marker, offset)
            offset = wait(b"]$ ", offset)
            send_keys(guest, keys("sudo umount /tmp/testfs\n"))
            offset = wait(b"]$ ", offset)
            send_keys(guest, keys("shutdown\n"))
            guest.wait(timeout=30)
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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build"))
    args = parser.parse_args()
    build = args.build.resolve()
    logs = build / "guest-logs"
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="fswrite-") as temp:
        for kind, create in (("vfat", fat32), ("exfat", exfat)):
            disk = Path(temp) / (kind + ".img")
            create(disk)
            for verify in (False, True):
                with tempfile.NamedTemporaryFile(dir=logs, prefix=f"{kind}-write-",
                                                 suffix=".log", delete=False) as f:
                    log = Path(f.name)
                print(f"{kind} {'verify' if verify else 'write'}: {log}", flush=True)
                boot(build / "kilons-fs-test.iso", disk, kind, verify, log)
    print("QEMU FAT32/exFAT write and remount PASS", flush=True)


if __name__ == "__main__":
    main()
