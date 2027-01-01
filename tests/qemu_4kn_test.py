#!/usr/bin/env python3
"""Boot GPT KILOFS on QEMU AHCI (512e) and NVMe (4Kn)."""
import argparse
import pathlib
import shutil
import struct
import subprocess
import tempfile
import time
import uuid
import zlib
from qemu_core_test import send_keys
from qemu_storage_test import keys

SECTOR = 4096
START = 256

def create_disk(volume, target, sector_size=SECTOR):
    size = volume.stat().st_size
    if not size or size % sector_size:
        raise ValueError("KILOFS volume must be sector aligned")
    sectors = size // sector_size
    # One 16 KiB entry array per GPT copy, followed by the backup header.
    table_sectors = 16384 // sector_size
    total = START + sectors + table_sectors + 1
    entries = bytearray(128 * 128)
    entries[:16] = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4").bytes_le
    entries[16:32] = uuid.uuid4().bytes_le
    struct.pack_into("<QQ", entries, 32, START, START + sectors - 1)
    disk_uuid = uuid.uuid4().bytes_le
    def header(current, other, table):
        h = bytearray(sector_size)
        struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 0x10000, 92, 0, 0,
                         current, other, 2 + table_sectors, total - table_sectors - 2, disk_uuid, table, 128, 128,
                         zlib.crc32(entries))
        struct.pack_into("<I", h, 16, zlib.crc32(h[:92]))
        return h
    mbr = bytearray(sector_size)
    mbr[450] = 0xee
    struct.pack_into("<II", mbr, 454, 1, min(total - 1, 0xffffffff))
    mbr[510:512] = b"\x55\xaa"
    with target.open("xb") as out, volume.open("rb") as src:
        out.truncate(total * sector_size)
        out.write(mbr)
        out.write(header(1, total - 1, 2))
        out.write(entries)
        out.seek((total - table_sectors - 1) * sector_size)
        out.write(entries)
        out.write(header(total - 1, 1, total - table_sectors - 1))
        out.seek(START * sector_size)
        shutil.copyfileobj(src, out)

def exercise(build, kind):
    logdir = build / "guest-logs"
    logdir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kilons-4kn-") as tmp:
        disk = pathlib.Path(tmp) / "disk.img"
        # QEMU's IDE/AHCI disk model only supports 512-byte logical sectors.
        sector_size = 512 if kind == "ahci" else SECTOR
        create_disk(build / "rootfs.kilofs", disk, sector_size)
        with tempfile.NamedTemporaryFile(prefix=f"sector-{kind}-", suffix=".log",
                                         dir=logdir, delete=False) as f:
            log = pathlib.Path(f.name)
        iso = build / f"kilons-{kind}-ro.iso"
        cmd = ["qemu-system-x86_64", "-m", "512M", "-cdrom", str(iso), "-boot", "d",
               "-no-reboot", "-display", "none", "-serial", f"file:{log}", "-monitor", "stdio"]
        if kind == "ahci":
            cmd += ["-device", "ich9-ahci,id=ahci", "-drive", f"file={disk},format=raw,if=none,id=d",
                    "-device", "ide-hd,drive=d,bus=ahci.0"]
        else:
            cmd += ["-drive", f"file={disk},format=raw,if=none,id=d",
                    "-device", "nvme,id=nvme0,serial=KILONS4KN",
                    "-device", "nvme-ns,drive=d,bus=nvme0,nsid=1,logical_block_size=4096,physical_block_size=4096"]
        print(f"{kind} {sector_size}-byte serial log: {log}", flush=True)
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as guest:
            def wait(marker, offset=0, timeout=90):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    data = log.read_bytes()
                    pos = data.find(marker, offset)
                    if pos >= 0:
                        return pos + len(marker)
                    if guest.poll() is not None or b"kilons: ERROR" in data:
                        break
                    time.sleep(.1)
                raise RuntimeError(f"Missing {marker!r} in {log}\n" + log.read_text(errors="replace"))
            try:
                wait(b"read-only KILOFS root mounted from selected controller")
                offset = wait(b"]$ ")
                send_keys(guest, keys("ls /mnt/disk/bin\n"))
                offset = wait(b"pksh", offset)
                wait(b"]$ ", offset)
                send_keys(guest, keys("shutdown\n"))
                if guest.wait(timeout=20) != 0:
                    raise RuntimeError(f"Guest shutdown failed: {log}")
                print(f"QEMU {kind} {sector_size}-byte GPT and read-only KILOFS PASS", flush=True)
            finally:
                if guest.poll() is None:
                    guest.terminate()
                    try:
                        guest.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        guest.kill()
                        guest.wait()

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build"))
    a = p.parse_args()
    for kind in ("ahci", "nvme"):
        exercise(a.build.resolve(), kind)
