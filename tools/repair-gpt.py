#!/usr/bin/env python3
"""Rebuild a damaged GPT on a new regular-file copy. Never edits the source."""
import argparse
import os
from pathlib import Path
import shutil
import stat
import struct
import zlib

S = 512
def inspect(f, sectors, lba):
    f.seek(lba*S)
    h=bytearray(f.read(S))
    if len(h)!=S or h[:8]!=b'EFI PART':
        return None
    rev,size,crc,res=struct.unpack_from('<IIII',h,8)
    if rev!=0x10000 or not 92<=size<=S or res or not any(h[56:72]):
        return None
    struct.pack_into('<I',h,16,0)
    if zlib.crc32(h[:size])!=crc:
        return None
    current,alternate,first,last=struct.unpack_from('<QQQQ',h,24)
    table,count,stride,crc=struct.unpack_from('<QIII',h,72)
    if current!=lba or alternate!=(sectors-1 if lba==1 else 1):
        return None
    if not (2<=first<=last<sectors-1 and 1<=count<=128 and stride in (128,256,512)):
        return None
    n=(count*stride+S-1)//S
    if not (2<=table and table+n<=sectors and
            (table+n<=first if lba==1 else last<table and table+n<=lba)):
        return None
    f.seek(table*S)
    entries=f.read(n*S)
    if len(entries)!=n*S or zlib.crc32(entries[:count*stride])!=crc:
        return None
    ranges=[]; ids=set()
    for i in range(count):
        e=entries[i*stride:(i+1)*stride]
        if not any(e[:16]):
            continue
        a,b=struct.unpack_from('<QQ',e,32)
        if not any(e[16:32]) or e[16:32] in ids or not first<=a<=b<=last:
            return None
        if any(a<=y and x<=b for x,y in ranges):
            return None
        ranges.append((a,b));ids.add(e[16:32])
    return h, entries, first, last, count, stride, crc

def compatible(a,b):
    return a[2:]==b[2:] and a[0][56:72]==b[0][56:72] and a[1]==b[1]

def repair(source,output):
    fd=os.open(source,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
    with os.fdopen(fd,'rb') as src:
        st=os.fstat(src.fileno())
        if not stat.S_ISREG(st.st_mode) or st.st_size%S or st.st_size<6*S:
            raise ValueError('source must be a sector-aligned regular image')
        sectors=st.st_size//S
        a,b=inspect(src,sectors,1),inspect(src,sectors,sectors-1)
        if not a and not b:
            raise ValueError('neither GPT is valid')
        if a and b and not compatible(a,b):
            raise ValueError('valid GPT copies conflict; manual selection required')
        h,entries,first,last,count,stride,crc=a or b
        n=len(entries)//S
        if 2+n>first or sectors-1-n<=last:
            raise ValueError('no room for both GPT tables')
        outfd=os.open(output,os.O_RDWR|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600)
        try:
            with os.fdopen(outfd,'w+b') as out:
                src.seek(0);shutil.copyfileobj(src,out,1024*1024)
                def header(current,alternate,table):
                    result=bytearray(h)
                    struct.pack_into('<QQ',result,24,current,alternate)
                    struct.pack_into('<Q',result,72,table)
                    struct.pack_into('<I',result,16,0)
                    size=struct.unpack_from('<I',result,12)[0]
                    struct.pack_into('<I',result,16,zlib.crc32(result[:size]))
                    return result
                # Publish backup first. Output is new and remains private until success.
                out.seek((sectors-1-n)*S);out.write(entries)
                out.write(header(sectors-1,1,sectors-1-n))
                out.flush();os.fsync(out.fileno())
                out.seek(2*S);out.write(entries)
                out.seek(S);out.write(header(1,sectors-1,2))
                out.seek(0);mbr=bytearray(out.read(S))
                mbr[446:510]=bytes(64)
                mbr[446:462]=struct.pack('<BBBBBBBBII',0,0,2,0,0xee,0xff,0xff,0xff,1,min(sectors-1,0xffffffff))
                mbr[510:512]=b'\x55\xaa'
                out.seek(0);out.write(mbr);out.flush();os.fsync(out.fileno())
                if not inspect(out,sectors,1) or not inspect(out,sectors,sectors-1):
                    raise ValueError('output verification failed')
        except BaseException:
            os.unlink(output)
            raise

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path);p.add_argument('new_image',type=Path)
    a=p.parse_args()
    try:
        repair(a.source,a.new_image)
    except (OSError,ValueError) as e:
        p.exit(1,f'repair-gpt: {e}\n')
    print(f'Created verified GPT copy {a.new_image}')
if __name__=='__main__':
    main()
