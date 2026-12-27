"""Exercise the offline converter with an independently encoded clean v2 image."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

B = 4096


def make_old(path):
    data = bytearray(2048 * B)
    def u16(off, n):
        struct.pack_into("<H", data, off, n)
    def u32(off, n):
        struct.pack_into("<I", data, off, n)
    def u64(off, n):
        struct.pack_into("<Q", data, off, n)
    for i, n in enumerate((0x3153464b, 2, B, 2048, 128, 39, 1, 7, 32)):
        u32(i * 4, n)
    for i in range(48):
        data[B + i // 8] |= 1 << (i % 8)
    data[2 * B] = 0x3f
    def inode(ino, kind, mode, parent, links, size, direct=(), single=0, double=0):
        off = 3 * B + ino * 128
        u16(off, kind)
        u16(off + 2, mode)
        u32(off + 4, 42)
        u32(off + 8, 43)
        u32(off + 12, links)
        u32(off + 16, parent)
        u64(off + 24, size)
        for i, b in enumerate(direct):
            u32(off + 32 + 4 * i, b)
        for i, t in enumerate((123, 456, 789)):
            u64(off + 96 + 8 * i, t)
        u32(off + 120, single)
        u32(off + 124, double)
    def entry(b, i, ino, kind, name):
        off = b * B + i * 128
        u32(off, ino)
        data[off + 4] = kind
        data[off + 5] = len(name)
        data[off + 6:off + 6 + len(name)] = name
    inode(1, 2, 0o755, 1, 1, 4 * 128, (39,))
    inode(2, 2, 0o750, 1, 1, 128, (40,))
    inode(3, 1, 0o640, 2, 2, 1040 * B + 1, (41,), 42, 44)
    inode(4, 3, 0o777, 1, 1, 8, (47,))
    inode(5, 4, 0o620, 1, 1, 0)
    for i, (ino, kind, name) in enumerate(((2, 2, b"dir"), (3, 1, b"alias"),
                                           (4, 3, b"link"), (5, 4, b"pipe"))):
        entry(39, i, ino, kind, name)
    entry(40, 0, 3, 1, b"file")
    data[41 * B:41 * B + 5] = b"first"
    u32(42 * B, 43)
    data[43 * B:43 * B + 6] = b"single"
    u32(44 * B, 45)
    u32(45 * B, 46)
    data[46 * B] = ord("Z")
    data[47 * B:47 * B + 8] = b"dir/file"
    path.write_bytes(data)


def inspect_new(path):
    data = path.read_bytes()
    def u16(off): return struct.unpack_from("<H", data, off)[0]
    def u32(off): return struct.unpack_from("<I", data, off)[0]
    def u64(off): return struct.unpack_from("<Q", data, off)[0]
    def inode(n): return (n // 128 * 1024 + 4 + n % 128 // 32) * B + n % 32 * 128
    def block(n, i):
        p = inode(n)
        if i < 16: return u32(p + 32 + i * 4)
        i -= 16
        if i < 1024:
            root = u32(p + 120)
            return u32(root * B + i * 4) if root else 0
        i -= 1024
        root = u32(p + 124)
        level = u32(root * B + i // 1024 * 4) if root else 0
        return u32(level * B + i % 1024 * 4) if level else 0
    def children(n):
        p = inode(n)
        result = {}
        for slot in range(u64(p + 24) // 128):
            off = block(n, slot // 32) * B + slot % 32 * 128
            ino = u32(off)
            if ino:
                name = data[off + 6:off + 6 + data[off + 5]].decode()
                result[name] = ino
        return result
    assert u32(4) == 3 and u32(32) == 1
    root = children(1)
    assert set(root) == {"dir", "alias", "link", "pipe"}
    ino = children(root["dir"])["file"]
    assert ino == root["alias"]
    p = inode(ino)
    assert (u16(p), u16(p + 2), u32(p + 4), u32(p + 8), u32(p + 12)) == (1, 0o640, 42, 43, 2)
    assert [u64(p + 96 + i * 8) for i in range(3)] == [123, 456, 789]
    assert u64(p + 24) == 1040 * B + 1
    assert data[block(ino, 0) * B: block(ino, 0) * B + 5] == b"first"
    assert not block(ino, 1)
    assert data[block(ino, 16) * B: block(ino, 16) * B + 6] == b"single"
    assert data[block(ino, 1040) * B] == ord("Z")
    assert u16(inode(root["link"])) == 3 and u16(inode(root["pipe"])) == 4
    assert data[block(root["link"], 0) * B: block(root["link"], 0) * B + 8] == b"dir/file"


def main():
    migrate, fsck = map(os.path.abspath, sys.argv[1:3])
    with tempfile.TemporaryDirectory() as tmp:
        old, new, bad = (Path(tmp) / name for name in ("old.img", "new.img", "bad.img"))
        make_old(old)
        before = hashlib.sha256(old.read_bytes()).digest()
        subprocess.run([migrate, old, new], check=True)
        subprocess.run([fsck, new], check=True)
        inspect_new(new)
        assert hashlib.sha256(old.read_bytes()).digest() == before
        saved = hashlib.sha256(new.read_bytes()).digest()
        assert subprocess.run([migrate, old, new], capture_output=True).returncode
        assert hashlib.sha256(new.read_bytes()).digest() == saved
        # Repair performs a read-only preflight. Ambiguous duplicate
        # directory names must not even change the superblock state.
        image = bytearray(new.read_bytes())
        root_inode = 4 * B + 128
        root_block = struct.unpack_from("<I", image, root_inode + 32)[0]
        records = root_block * B
        names = {}
        for i in range(4):
            off = records + i * 128
            length = image[off + 5]
            names[bytes(image[off + 6:off + 6 + length])] = off
        assert b"link" in names and b"pipe" in names
        off = names[b"pipe"]
        image[off + 6:off + 10] = b"link"
        ambiguous = Path(tmp) / "ambiguous.img"
        ambiguous.write_bytes(image)
        assert subprocess.run([fsck, "--repair", ambiguous], capture_output=True).returncode
        assert ambiguous.read_bytes() == image
        # A root link-count mismatch is unambiguous and repairable.
        image = bytearray(new.read_bytes())
        struct.pack_into("<I", image, root_inode + 12, 7)
        repairable = Path(tmp) / "repairable.img"
        repairable.write_bytes(image)
        assert subprocess.run([fsck, repairable], capture_output=True).returncode
        subprocess.run([fsck, "--repair", repairable], check=True)
        subprocess.run([fsck, repairable], check=True)
        assert struct.unpack_from("<I", repairable.read_bytes(), root_inode + 12)[0] == 1
        dirty = bytearray(new.read_bytes())
        # All superblock copies agree on the dirty state.
        total_blocks = len(dirty) // B
        for base in range(0, total_blocks, 1024):
            struct.pack_into("<I", dirty, base * B + 32, 2)
        dirty_path = Path(tmp) / "dirty.img"
        dirty_path.write_bytes(dirty)
        assert subprocess.run([fsck, dirty_path], capture_output=True).returncode
        subprocess.run([fsck, "--repair", dirty_path], check=True)
        subprocess.run([fsck, dirty_path], check=True)
        assert struct.unpack_from("<I", dirty_path.read_bytes(), 32)[0] == 1
        corrupt = bytearray(old.read_bytes())
        corrupt[7 * B] = 1
        bad.write_bytes(corrupt)
        target = Path(tmp) / "rejected.img"
        assert subprocess.run([migrate, bad, target], capture_output=True).returncode
        assert not target.exists()
        corrupt[7 * B] = 0
        corrupt[B + 39 // 8] &= ~(1 << (39 % 8))
        bad.write_bytes(corrupt)
        assert subprocess.run([migrate, bad, target], capture_output=True).returncode
        assert not target.exists()
    print("KILOFS v2 offline migration, sparse blocks, metadata, hard links and refusal PASS")


if __name__ == "__main__":
    main()
