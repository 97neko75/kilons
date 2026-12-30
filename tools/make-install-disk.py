#!/usr/bin/env python3
"""Create or verify a bootable kilons GPT disk image. Never opens devices for writing."""
import argparse
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from kilons_version import release_version

S = 512
ALIGN = 2048
BIOS_START, BIOS_END = 2048, 4095
ESP_START, ESP_SECTORS = 4096, 131072
ROOT_START = ESP_START + ESP_SECTORS
BIOS_TYPE = b"Hah!IdontNeedEFI"
ESP_TYPE = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le
ROOT_TYPE = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4").bytes_le

def crc(data):
    return zlib.crc32(data) & 0xffffffff

def put16(buf, offset, value):
    struct.pack_into("<H", buf, offset, value)

def put32(buf, offset, value):
    struct.pack_into("<I", buf, offset, value)

def put64(buf, offset, value):
    struct.pack_into("<Q", buf, offset, value)

def entry(kind, ident, first, last, name):
    out = bytearray(128)
    out[:16], out[16:32] = kind, ident
    put64(out, 32, first)
    put64(out, 40, last)
    label = name.encode("utf-16le")
    out[56:56 + len(label)] = label
    return out

def header(current, alternate, last_usable, disk_id, table_lba, entries):
    h = bytearray(S)
    struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 0x10000,
                     92, 0, 0, current, alternate, 34, last_usable,
                     disk_id, table_lba, 128, 128, crc(entries))
    put32(h, 16, crc(h[:92]))
    return h

def short_name(name):
    base, dot, ext = name.upper().partition(".")
    if (not base or len(base) > 8 or len(ext) > 3 or
            any(c not in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_~-" for c in base + ext)):
        raise ValueError("invalid short name " + name)
    return (base.ljust(8) + ext.ljust(3)).encode("ascii")

def lfn_entries(name, short):
    if name.upper() == short[:8].decode().rstrip() + (("." + short[8:].decode().rstrip()) if short[8:].strip() else ""):
        return []
    units = list(struct.unpack("<" + "H" * len(name), name.encode("utf-16le")))
    units.append(0)
    while len(units) % 13:
        units.append(0xffff)
    checksum = 0
    for c in short:
        checksum = (((checksum & 1) << 7) | (checksum >> 1)) + c
        checksum &= 255
    result = []
    for i in range(len(units) // 13, 0, -1):
        e = bytearray(32)
        e[0], e[11], e[13] = i | (0x40 if i == len(units) // 13 else 0), 0x0f, checksum
        chars = units[(i - 1) * 13:i * 13]
        for off, val in zip((1,3,5,7,9,14,16,18,20,22,24,28,30), chars):
            put16(e, off, val)
        result.append(e)
    return result

class Fat32:
    """Small deterministic FAT32 writer for the EFI system partition."""
    def __init__(self, out, start, sectors):
        self.out, self.start, self.sectors = out, start, sectors
        self.reserved, self.fats = 32, 2
        self.fat_sectors = 1
        while True:
            clusters = sectors - self.reserved - 2 * self.fat_sectors
            needed = (4 * (clusters + 2) + S - 1) // S
            if needed <= self.fat_sectors:
                break
            self.fat_sectors = needed
        self.data_start = self.reserved + 2 * self.fat_sectors
        self.clusters = sectors - self.data_start
        if self.clusters < 65525:
            raise ValueError("ESP too small for FAT32")
        self.fat = bytearray(self.fat_sectors * S)
        put32(self.fat, 0, 0x0ffffff8)
        put32(self.fat, 4, 0xffffffff)
        self.next_cluster = 2
        self.dirs = {}
        self.allocate_dir("/")
    def at(self, rel, data):
        self.out.seek((self.start + rel) * S)
        self.out.write(data)
    def cluster_offset(self, cluster):
        return self.data_start + cluster - 2
    def allocate(self, count):
        if count < 1 or self.next_cluster + count > self.clusters + 2:
            raise ValueError("ESP out of space")
        first = self.next_cluster
        self.next_cluster += count
        for c in range(first, first + count):
            put32(self.fat, c * 4, c + 1 if c + 1 < first + count else 0x0fffffff)
        return first
    def allocate_dir(self, path):
        cluster = self.allocate(1)
        self.dirs[path] = [cluster, bytearray()]
        return cluster
    def add_entry(self, parent, name, alias, cluster, size, directory=False):
        short = short_name(alias)
        buf = self.dirs[parent][1]
        for e in lfn_entries(name, short):
            buf.extend(e)
        e = bytearray(32)
        e[:11], e[11] = short, 0x10 if directory else 0x20
        put16(e, 20, cluster >> 16)
        put16(e, 26, cluster & 0xffff)
        put32(e, 28, size)
        # FAT date 1980-01-01, including files created without a clock.
        for off in (16,18,24):
            put16(e, off, 0x21)
        buf.extend(e)
        if len(buf) > S - 32:
            raise ValueError("directory exceeds one cluster")
    def mkdir(self, path, alias=None):
        parent, _, name = path.rpartition("/")
        parent = parent or "/"
        cluster = self.allocate_dir(path)
        self.add_entry(parent, name, alias or name, cluster, 0, True)
        for name, c in ((".", cluster), ("..", self.dirs[parent][0] if parent != "/" else 0)):
            e = bytearray(32)
            e[:11] = name.ljust(11).encode()
            e[11] = 0x10
            put16(e, 20, c >> 16)
            put16(e, 26, c & 0xffff)
            self.dirs[path][1].extend(e)
    def file(self, path, alias, data):
        parent, _, name = path.rpartition("/")
        parent = parent or "/"
        n = len(data)
        cluster = self.allocate((n + S - 1) // S) if n else 0
        if n:
            self.at(self.cluster_offset(cluster), data + bytes((-n) % S))
        self.add_entry(parent, name, alias, cluster, n)
    def finish(self):
        b = bytearray(S)
        b[:3], b[3:11] = b"\xeb\x58\x90", b"KILONS  "
        put16(b, 11, S)
        b[13] = 1
        put16(b, 14, self.reserved)
        b[16] = 2
        b[21] = 0xf8
        put16(b, 24, 63)
        put16(b, 26, 255)
        put32(b, 28, self.start)
        put32(b, 32, self.sectors)
        put32(b, 36, self.fat_sectors)
        put32(b, 44, 2)
        put16(b, 48, 1)
        put16(b, 50, 6)
        b[64], b[66] = 0x80, 0x29
        put32(b, 67, 0x4b494c4f)
        b[71:82], b[82:90] = b"KILONS ESP ", b"FAT32   "
        b[510:512] = b"\x55\xaa"
        fs = bytearray(S)
        put32(fs, 0, 0x41615252)
        put32(fs, 484, 0x61417272)
        put32(fs, 488, self.clusters - (self.next_cluster - 2))
        put32(fs, 492, self.next_cluster)
        put32(fs, 508, 0xaa550000)
        for pos, data in ((0,b),(1,fs),(6,b),(7,fs),(32,self.fat),
                          (32 + self.fat_sectors,self.fat)):
            self.at(pos, data)
        for cluster, data in self.dirs.values():
            self.at(self.cluster_offset(cluster), data + bytes(S - len(data)))

def create(args):
    out = args.output.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError("output exists; choose a new image path")
    root = args.rootfs.read_bytes()
    if len(root) < 4096 or len(root) % 4096 or len(root) > 128 * 1024 * 1024:
        raise ValueError("invalid KILOFS size")
    if root[:4] != b"KFS1" or struct.unpack_from("<II", root, 8) != (4096,len(root)//4096):
        raise ValueError("invalid KILOFS superblock")
    # Validate the actual filesystem and required boot programs with the project tool.
    with tempfile.TemporaryDirectory(prefix=".kilons-install-", dir=out.parent) as tmp:
        tmp = Path(tmp)
        subprocess.run([str(args.deploy.resolve()), "install", str(args.rootfs.resolve()),
                        str(tmp / "checked.kfs")], check=True)
        kernel = tmp / "kernel.elf"
        subprocess.run([args.objcopy, "--strip-debug", str(args.kernel), str(kernel)], check=True)
        if kernel.read_bytes()[:7] != b"\x7fELF\x02\x01\x01":
            raise ValueError("kernel must be ELF64")
        init = args.initramfs.read_bytes()
        if init[:4] != b"KFS1":
            raise ValueError("invalid initramfs")
        root_sectors = len(root) // S
        total = ((ROOT_START + root_sectors + 33 + ALIGN - 1) // ALIGN) * ALIGN
        root_id, disk_id = uuid.uuid4(), uuid.uuid4()
        entries = bytearray(128 * 128)
        entries[0:128] = entry(BIOS_TYPE, uuid.uuid4().bytes_le, BIOS_START, BIOS_END, "kilons BIOS")
        entries[128:256] = entry(ESP_TYPE, uuid.uuid4().bytes_le, ESP_START,
                                 ESP_START + ESP_SECTORS - 1, "kilons ESP")
        entries[256:384] = entry(ROOT_TYPE, root_id.bytes_le, ROOT_START,
                                 ROOT_START + root_sectors - 1, "kilons root")
        version = release_version()
        cfg = (f"timeout: 3\ndefault_entry: 1\ninterface_branding: kilons {version}\n"
               f"/kilons {version}\n    protocol: limine\n"
               f"    path: boot():/boot/kilons/kernel.elf\n"
               f"    module_path: boot():/boot/kilons/initrd.img\n"
               f"    module_string: rootfs-uuid-{root_id}-rw\n"
               f"/kilons {version} recovery (read-only)\n"
               f"    protocol: limine\n"
               f"    path: boot():/boot/kilons/kernel.elf\n"
               f"    module_path: boot():/boot/kilons/initrd.img\n"
               f"    module_string: rootfs\n")
        # The installer patches the UUID in the first sector only.
        if cfg.encode().find(b"rootfs-uuid-") + len(b"rootfs-uuid-") + 36 + 4 >= S:
            raise ValueError("root UUID must fit in the first config sector")
        image = tmp / "disk.img"
        with image.open("w+b") as f:
            f.truncate(total * S)
            mbr = bytearray(S)
            mbr[446 + 4] = 0xee
            put32(mbr, 454, 1)
            put32(mbr, 458, min(total - 1, 0xffffffff))
            mbr[510:512] = b"\x55\xaa"
            f.write(mbr)
            f.write(header(1, total-1, total-34, disk_id.bytes_le, 2, entries))
            f.write(entries)
            f.seek((total-33)*S)
            f.write(entries)
            f.write(header(total-1, 1, total-34, disk_id.bytes_le, total-33, entries))
            fat = Fat32(f, ESP_START, ESP_SECTORS)
            for path in ("/boot", "/boot/limine", "/boot/kilons", "/EFI", "/EFI/BOOT"):
                fat.mkdir(path)
            fat.file("/boot/limine/limine.conf", "LIMINE~1.CON", cfg.encode())
            fat.file("/boot/limine/limine-bios.sys", "LIMINE~1.SYS",
                     (args.limine_dir / "limine-bios.sys").read_bytes())
            fat.file("/boot/kilons/kernel.elf", "KERNEL.ELF", kernel.read_bytes())
            fat.file("/boot/kilons/initrd.img", "INITRD.IMG", init)
            fat.file("/EFI/BOOT/BOOTX64.EFI", "BOOTX64.EFI",
                     (args.limine_dir / "BOOTX64.EFI").read_bytes())
            fat.file("/boot/limine/LICENSE", "LICENSE", (args.limine_dir / "LICENSE").read_bytes())
            fat.file("/boot/limine/3RDPARTY.md", "3RDPARTY.MD",
                     (args.limine_dir / "3RDPARTY.md").read_bytes())
            if args.license:
                fat.mkdir("/licenses")
                for source, name in args.license:
                    fat.file("/licenses/"+name, name, Path(source).read_bytes())
            fat.finish()
            f.seek(ROOT_START*S)
            f.write(root)
            f.flush()
            os.fsync(f.fileno())
        subprocess.run([str((args.limine_dir / "limine").resolve()), "bios-install",
                        "--no-gpt-to-mbr-isohybrid-conversion", str(image), "1"], check=True)
        verify(image)
        os.link(image, out)
        fd = os.open(out.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    print(f"Created {out} ({total*S} bytes, root UUID {root_id})")

def verify(path):
    size = path.stat().st_size
    if size % S or size < (ROOT_START + 34)*S:
        raise ValueError("invalid disk size")
    total = size // S
    with path.open("rb") as f:
        def read(lba, n):
            f.seek(lba*S)
            data = f.read(n*S)
            if len(data) != n*S:
                raise ValueError("short read")
            return data
        mbr = read(0,1)
        if mbr[510:] != b"\x55\xaa" or mbr[450] != 0xee:
            raise ValueError("invalid protective MBR")
        tables = []
        disk_ids = []
        for at, other, table in ((1,total-1,2),(total-1,1,total-33)):
            h = bytearray(read(at,1))
            if h[:8] != b"EFI PART" or struct.unpack_from("<I",h,12)[0] != 92:
                raise ValueError("invalid GPT header")
            saved = struct.unpack_from("<I",h,16)[0]
            put32(h,16,0)
            if crc(h[:92]) != saved or struct.unpack_from("<QQ",h,24) != (at,other):
                raise ValueError("GPT header CRC or location mismatch")
            disk_ids.append(bytes(h[56:72]))
            if struct.unpack_from("<QIII",h,72) != (table,128,128,struct.unpack_from("<I",h,88)[0]):
                raise ValueError("invalid GPT table geometry")
            entries = read(table,32)
            if crc(entries) != struct.unpack_from("<I",h,88)[0]:
                raise ValueError("GPT entries CRC mismatch")
            tables.append(entries)
        if tables[0] != tables[1]:
            raise ValueError("conflicting GPT tables")
        e = tables[0]
        if e[:16] != BIOS_TYPE or e[128:144] != ESP_TYPE or e[256:272] != ROOT_TYPE:
            raise ValueError("unexpected partition types")
        ids = [disk_ids[0], e[16:32], e[144:160], e[272:288]]
        if disk_ids[0] != disk_ids[1] or not all(any(x) for x in ids) or len(set(ids)) != 4:
            raise ValueError("missing, duplicate or conflicting GPT UUIDs")
        if struct.unpack_from("<QQ",e,32) != (BIOS_START,BIOS_END) or            struct.unpack_from("<QQ",e,160) != (ESP_START,ESP_START+ESP_SECTORS-1):
            raise ValueError("unexpected partition layout")
        first,last = struct.unpack_from("<QQ",e,288)
        if first != ROOT_START or last >= total-33 or last < first or (last-first+1)%8:
            raise ValueError("invalid KILOFS partition range")
        b = read(ESP_START,1)
        if b[510:] != b"\x55\xaa" or struct.unpack_from("<H",b,11)[0] != S or b[82:90] != b"FAT32   ":
            raise ValueError("invalid FAT32 ESP")
        # The installer writes limine.conf in cluster 8 of this generated ESP.
        reserved = struct.unpack_from("<H", b, 14)[0]
        fat = struct.unpack_from("<I", b, 36)[0]
        cfg = read(ESP_START + reserved + 2*fat + 6, 1).rstrip(b"\0")
        matches = re.findall(rb"(?m)^    module_string: rootfs-uuid-([^\r\n]+)-rw\r?$", cfg)
        if len(matches) != 1:
            raise ValueError("missing or ambiguous root UUID in Limine configuration")
        try:
            value = matches[0].decode("ascii")
            root_uuid = bytes.fromhex(value) if len(value) == 32 else uuid.UUID(value).bytes_le
        except (ValueError, UnicodeDecodeError) as exc:
            raise ValueError("invalid root UUID in Limine configuration") from exc
        if len(root_uuid) != 16 or root_uuid != e[272:288]:
            raise ValueError("Limine root UUID does not match the GPT root partition")
        k = read(first,1)
        if k[:4] != b"KFS1" or struct.unpack_from("<I",k,12)[0] * 8 != last-first+1:
            raise ValueError("KILOFS partition size mismatch")
    return True

def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="command", required=True)
    c = sub.add_parser("create")
    for name in ("rootfs","initramfs","kernel","limine-dir","deploy","output"):
        c.add_argument("--"+name, type=Path, required=True)
    c.add_argument("--objcopy", default="objcopy")
    c.add_argument("--license", nargs=2, action="append", default=[], metavar=("SOURCE", "8.3NAME"))
    v = sub.add_parser("verify")
    v.add_argument("image",type=Path)
    a = p.parse_args()
    try:
        if a.command == "create":
            names=set()
            for source,name in a.license:
                short_name(name)
                if name.upper() in names:
                    raise ValueError("duplicate license name "+name)
                names.add(name.upper())
            create(a)
        else:
            verify(a.image)
            print("GPT, ESP and KILOFS layout PASS")
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        p.exit(1, f"make-install-disk: {e}\n")

if __name__ == "__main__":
    main()
