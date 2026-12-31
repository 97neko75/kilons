"""native tools: host command, error, binary and interactive editor tests."""
import base64
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import time

BIN = Path(sys.argv[1]).resolve()
count = 0

def run(name, args=(), data=b"", code=0, out=None, env=None):
    global count
    if env is not None:
        env = {**{k: os.environ[k] for k in ("ASAN_OPTIONS", "UBSAN_OPTIONS")
                  if k in os.environ}, **env}
    p = subprocess.run([str(BIN/name), *map(str, args)], input=data,
                       capture_output=True, timeout=10, env=env)
    assert p.returncode == code, (name, args, p.returncode, p.stderr, p.stdout[:200])
    if out is not None:
        assert p.stdout == out, (name, args, p.stdout[:500], out[:500], p.stderr)
    count += 1
    return p

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    def file(name, data):
        p = d/name
        p.write_bytes(data)
        return p

    binary = bytes(range(256))*3 + b"hello\0world"
    for name, encoder in (("base32", base64.b32encode), ("base64", base64.b64encode)):
        for n in (0, 1, 2, 3, 4, 5, 7, 64, len(binary)):
            raw = binary[:n]
            encoded = encoder(raw)
            run(name, ("-w", "0"), raw, out=encoded)
            run(name, ("-d",), encoded, out=raw)
        run(name, ("-d",), b"!!!!", code=1)
        run(name, ("-d",), b"========", code=1)
    run("base64", (), b"hello", out=b"aGVsbG8=\n")
    a = file("a", b"a\nc\ne\n")
    b = file("b", b"b\nc\nf\n")
    run("comm", (a,b), out=b"a\n\tb\n\t\tc\ne\n\tf\n")
    run("comm", ("-12",a,b), out=b"c\n")
    run("paste", (a,b), out=b"a\tb\nc\tc\ne\tf\n")
    run("paste", ("-s","-d",":",a), out=b"a:c:e\n")
    run("rev", (), "ab中\nxyz\n".encode(), out="中ba\nzyx\n".encode())
    run("tac", (), b"a\nb\nc\n", out=b"c\nb\na\n")
    run("strings", ("-n","4"), b"\0abc\0abcdEF\0xyz\nhello", out=b"abcdEF\nhello\n")
    run("grep", ("-n","-i","foo"), b"Foo\nbar\nfood\n", out=b"1:Foo\n3:food\n")
    run("grep", ("-E","-x","a[0-9]+"), b"a4\na\na22\n", out=b"a4\na22\n")
    run("grep", ("-F","-v","."), b"a.b\nabc\n", out=b"abc\n")
    run("grep", ("-q","absent"), b"present\n", code=1, out=b"")
    run("grep", ("[",), b"abc", code=2)
    run("tr", ("a-z","A-Z"), b"hello\n", out=b"HELLO\n")
    run("tr", ("-d","[:digit:]"), b"a1b2\n", out=b"ab\n")
    run("tr", ("-s"," "), b"a   b  ", out=b"a b ")
    run("expand", ("-t","4"), b"a\tb\n", out=b"a   b\n")
    run("unexpand", ("-a","-t","4"), b"a   b\n", out=b"a\tb\n")
    run("fold", ("-w","3"), b"abcdef\n", out=b"abc\ndef\n")
    run("nl", ("-w","2","-s",":"), b"a\n\nb\n", out=b" 1:a\n  :\n 2:b\n")
    run("od", ("-A","n","-t","x1"), b"AB", out=b" 41 42\n")
    run("seq", ("-s",",","2","2","6"), out=b"2,4,6\n")
    run("seq", ("3","-1","-1"), out=b"3\n2\n1\n0\n-1\n")
    run("seq", ("-2","0"), out=b"-2\n-1\n0\n")
    run("printenv", ("A",), out=b"value\n", env={"A":"value"})
    run("printenv", ("MISSING",), code=1, out=b"", env={})
    with subprocess.Popen([str(BIN/"yes"),"ok"], stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL) as p:
        assert p.stdout.read(9) == b"ok\nok\nok\n"
        p.stdout.close()
        p.wait(timeout=5)
    run("xargs", ("-n","2",str(Path("/bin/echo"))), b"a b c\n", out=b"a b\nc\n")
    run("xargs", ("-0","-n","2","/bin/echo"), b"a b\0c\0", out=b"a b c\n")
    run("xargs", ("-r","/bin/echo"), b"", out=b"")
    link = d/"link"
    link.symlink_to(a.name)
    run("readlink", (link,), out=b"a\n")
    run("realpath", (link,), out=(str(a.resolve())+"\n").encode())
    run("readlink", (d/"missing",), code=1, out=b"")
    run("find", (d,"-maxdepth","1","-type","l","-print0"), out=os.fsencode(link)+b"\0")
    run("ls", ("-d",a), out=os.fsencode(a)+b"\n")
    run("stat", ("-c","%s",a), out=b"6\n")
    run("rm", ("-f",d/"absent"), out=b"")
    tree=d/"tree"; tree.mkdir(); (tree/"file").write_text("x")
    (tree/"link").symlink_to(a)
    run("rm", ("-r",tree), out=b"")
    assert a.exists() and not tree.exists()
    run("sync", ("--invalid",), code=2, out=b"")  # do not sync the host

    # Use a real PTY to exercise terminal mode changes and escape sequences.
    dest = d/"edit.txt"
    master, slave = pty.openpty()
    proc = subprocess.Popen([str(BIN/"vi"),str(dest)], stdin=slave, stdout=slave, stderr=slave,
                            close_fds=True, start_new_session=True)
    output = bytearray()
    def wait_for(marker, timeout=5):
        deadline = time.monotonic()+timeout
        while marker not in output and time.monotonic()<deadline:
            if select.select([master],[],[],.1)[0]:
                try: output.extend(os.read(master,65536))
                except OSError: break
        assert marker in output, (marker, bytes(output[-500:]), proc.poll())
    try:
        wait_for(b"edit.txt")
        os.write(master,b"ihello world")
        time.sleep(.1)
        os.write(master,b"\x1b")
        time.sleep(.12)
        os.write(master,b":wq\n")
        assert proc.wait(timeout=8)==0
        assert dest.read_bytes()==b"hello world\n", dest.read_bytes()
    finally:
        if proc.poll() is None: proc.kill(); proc.wait()
        os.close(master);os.close(slave)
    master, slave=pty.openpty()
    proc=subprocess.Popen([str(BIN/"vi"),str(dest)],stdin=slave,stdout=slave,stderr=slave,
                          close_fds=True,start_new_session=True)
    output.clear()
    try:
        wait_for(b"edit.txt")
        os.write(master,b"dd")
        time.sleep(.05)
        os.write(master,b"u")
        time.sleep(.05)
        os.write(master,b"/world\n")
        time.sleep(.05)
        os.write(master,b":q!\n")
        assert proc.wait(timeout=8)==0
        assert dest.read_bytes()==b"hello world\n"
    finally:
        if proc.poll() is None: proc.kill();proc.wait()
        os.close(master);os.close(slave)
    run("vi", (dest,), code=1, out=b"")
    assert b"usage: vi [file]" in subprocess.check_output([str(BIN/"vi"),"--help"])
    # Saving through a symbolic link must replace its target, preserve the
    # link and mode, and leave no temporary files in the directory.
    dest.chmod(0o640)
    alias=d/"edit-link"
    alias.symlink_to(dest.name)
    master,slave=pty.openpty()
    proc=subprocess.Popen([str(BIN/"vi"),str(alias)],stdin=slave,stdout=slave,stderr=slave,
                          close_fds=True,start_new_session=True)
    output.clear()
    try:
        wait_for(b"edit-link")
        os.write(master,b"iX")
        time.sleep(.08)
        os.write(master,b"\x1b")
        time.sleep(.12)
        os.write(master,b":wq\n")
        assert proc.wait(timeout=8)==0
        assert alias.is_symlink() and dest.read_bytes()==b"Xhello world\n"
        assert dest.stat().st_mode & 0o777 == 0o640
        assert not list(d.glob(".vi-*"))
    finally:
        if proc.poll() is None: proc.kill();proc.wait()
        os.close(master);os.close(slave)

print(f"native tools PASS ({count} command cases and 3 PTY editing sessions)")
