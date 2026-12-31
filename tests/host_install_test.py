#!/usr/bin/env python3
"""Exercise the actual guest installer algorithm against regular files."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

source, runner = map(Path, sys.argv[1:3])
uuid_runner=Path(sys.argv[3]).resolve() if len(sys.argv)>3 else None
source, runner = source.resolve(), runner.resolve()
S = 512

def crc(b):
    return zlib.crc32(b) & 0xffffffff

def read(f, off, n):
    f.seek(off)
    data = f.read(n)
    assert len(data) == n
    return data

def header(f, lba, other, table, total):
    h = bytearray(read(f,lba*S,S))
    assert h[:8] == b"EFI PART"
    saved = struct.unpack_from("<I",h,16)[0]
    struct.pack_into("<I",h,16,0)
    assert crc(h[:92]) == saved
    assert struct.unpack_from("<QQQQ",h,24) == (lba,other,34,total-34)
    assert struct.unpack_from("<Q",h,72)[0] == table
    e = read(f,table*S,16384)
    assert crc(e) == struct.unpack_from("<I",h,88)[0]
    return bytes(h[56:72]),e

def config(f):
    b = read(f,4096*S,S)
    reserved = struct.unpack_from("<H",b,14)[0]
    fat = struct.unpack_from("<I",b,36)[0]
    return read(f,(4096+reserved+2*fat+6)*S,S)

def fat_file(f, path):
    # Independently parse the ESP's FAT and VFAT names, as a firmware reader
    # would. Check allocation chains and long-name checksums along the way.
    b=read(f,4096*S,S)
    assert b[510:]==b"\x55\xaa"
    reserved=struct.unpack_from("<H",b,14)[0]
    fats,spc=b[16],b[13]
    fat_sectors=struct.unpack_from("<I",b,36)[0]
    root=struct.unpack_from("<I",b,44)[0]
    assert spc==1 and fats==2
    fat=read(f,(4096+reserved)*S,fat_sectors*S)
    data=4096+reserved+fats*fat_sectors
    def chain(cluster):
        out=bytearray()
        seen=set()
        while cluster<0x0ffffff8:
            assert 2<=cluster<len(fat)//4 and cluster not in seen
            seen.add(cluster)
            out.extend(read(f,(data+cluster-2)*S,S))
            cluster=struct.unpack_from("<I",fat,cluster*4)[0]&0x0fffffff
        return bytes(out)
    def directory(cluster):
        entries={}
        lfn=[]
        for off in range(0,len(buf:=chain(cluster)),32):
            e=buf[off:off+32]
            if not e[0]:break
            if e[0]==0xe5:lfn=[];continue
            if e[11]==0x0f:
                lfn.append(e);continue
            alias=e[:8].decode().rstrip()
            ext=e[8:11].decode().rstrip()
            if ext:alias+="."+ext
            name=alias
            if lfn:
                checksum=0
                for c in e[:11]:checksum=(((checksum&1)<<7)+(checksum>>1)+c)&255
                assert all(x[13]==checksum for x in lfn)
                assert lfn[0][0]&0x40 and [x[0]&31 for x in lfn]==list(range(len(lfn),0,-1))
                chars=b"".join(x[a:a+2] for x in reversed(lfn)
                    for a in (1,3,5,7,9,14,16,18,20,22,24,28,30))
                words=struct.unpack("<"+"H"*(len(chars)//2),chars)
                stop=words.index(0) if 0 in words else len(words)
                name=chars[:stop*2].decode("utf-16le")
            lfn=[]
            c=(struct.unpack_from("<H",e,20)[0]<<16)|struct.unpack_from("<H",e,26)[0]
            entries[name.lower()]=(c,struct.unpack_from("<I",e,28)[0],bool(e[11]&16))
        return entries
    cluster=root
    parts=path.lower().strip("/").split("/")
    for i,part in enumerate(parts):
        cluster,size,isdir=directory(cluster)[part]
        if i<len(parts)-1:assert isdir
        else:
            assert not isdir
            return chain(cluster)[:size] if size else b""

def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        while b := f.read(1024*1024): h.update(b)
    return h.hexdigest()

before = digest(source)
total = source.stat().st_size // S
with tempfile.TemporaryDirectory(prefix="kilons-install-test-") as tmp:
    target = Path(tmp)/"target.img"
    enlarged = total+8192
    with target.open("wb") as f: f.truncate(enlarged*S)
    subprocess.run([runner,source,target,str(total),str(enlarged)],check=True)
    with source.open("rb") as a, target.open("rb") as b:
        disk,entries = header(b,1,enlarged-1,2,enlarged)
        assert header(b,enlarged-1,1,enlarged-33,enlarged)==(disk,entries)
        new_id=bytes.fromhex("42112233445566478899aabbccddeeff")
        assert entries[272:288]==new_id
        cfg=fat_file(b,"/boot/limine/limine.conf")
        assert cfg[:S].ljust(S,b"\0")==config(b)
        assert b"recovery (read-only)" in cfg
        assert cfg.count(b"rootfs-uuid-")==1
        assert b"    module_string: rootfs\n" in cfg
        import uuid
        assert b"rootfs-uuid-"+str(uuid.UUID(bytes_le=new_id)).encode()+b"-rw" in cfg
        assert fat_file(b,"/EFI/BOOT/BOOTX64.EFI")[:2]==b"MZ"
        assert fat_file(b,"/boot/kilons/kernel.elf")[:4]==b"\x7fELF"
        assert fat_file(b,"/boot/kilons/initrd.img")[:4]==b"KFS1"
        assert len(fat_file(b,"/boot/limine/limine-bios.sys"))>0
        assert len(fat_file(b,"/licenses/CONSOLE.TXT"))>0
        assert read(a,0,440)==read(b,0,440)  # Limine MBR boot code retained
        first,last=struct.unpack_from("<QQ",entries,288)
        for off in range(first*S,(last+1)*S,1024*1024):
            n=min(1024*1024,(last+1)*S-off)
            assert read(a,off,n)==read(b,off,n)
        assert read(b,first*S,4)==b"KFS1"
    if uuid_runner:
        subprocess.run([uuid_runner,target,str(enlarged)],check=True)
    # A damaged header, table, config or KILOFS must fail before any write.
    for offset in (512+16,1024+16,(total-1)*S+16,135168*S):
        bad=Path(tmp)/"bad.img"
        with source.open("rb") as f, bad.open("wb") as out:
            while chunk:=f.read(1024*1024): out.write(chunk)
        with bad.open("r+b") as f:
            f.seek(offset)
            old=f.read(1)
            assert old
            f.seek(offset)
            f.write(bytes([old[0]^0xff]))
        subprocess.run([runner,bad,target,str(total),str(enlarged),"--reject"],check=True)
        bad.unlink()
    # Accept old v0.6.19 raw-GPT strings as well as standard UUIDs.
    # Reject a well-formed UUID that names a different partition.
    legacy=Path(tmp)/"legacy.img"
    import uuid
    with source.open("rb") as f,legacy.open("wb") as out:
        while chunk:=f.read(1024*1024):out.write(chunk)
    with legacy.open("r+b") as f:
        _,entries=header(f,1,total-1,2,total)
        b=read(f,4096*S,S)
        lba=4096+struct.unpack_from("<H",b,14)[0]+2*struct.unpack_from("<I",b,36)[0]+6
        cfg=read(f,lba*S,S)
        standard=str(uuid.UUID(bytes_le=entries[272:288])).encode()
        assert standard in cfg
        raw=entries[272:288].hex().encode()
        f.seek(lba*S);f.write(cfg.replace(standard,raw).ljust(S,b"\0")[:S])
    subprocess.run([runner,legacy,target,str(total),str(enlarged),"--validate"],check=True)
    subprocess.run([runner,legacy,target,str(total),str(enlarged),"--copy"],check=True)
    with target.open("rb") as f:
        _,entries=header(f,1,enlarged-1,2,enlarged)
        cfg=fat_file(f,"/boot/limine/limine.conf")
        assert b"rootfs-uuid-"+entries[272:288].hex().encode()+b"-rw" in cfg
    if uuid_runner:
        subprocess.run([uuid_runner,target,str(enlarged)],check=True)
    with legacy.open("r+b") as f:
        cfg=read(f,lba*S,S)
        f.seek(lba*S);f.write(cfg.replace(raw,b"0"*32))
    subprocess.run([runner,legacy,target,str(total),str(enlarged),"--reject"],check=True)
assert digest(source)==before
print("Installer copy, UUID, GPT relocation, failure injection and source preservation PASS")
