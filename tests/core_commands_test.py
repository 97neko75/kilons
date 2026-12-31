#!/usr/bin/env python3
"""Run the core commands against temporary files and a local HTTP server."""
import gzip
import http.server
import io
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import threading

bindir = Path(sys.argv[1]).resolve()
env = dict(os.environ, PATH=str(bindir) + os.pathsep + os.environ["PATH"])

def run(name, *args, cwd=None, data=None, status=0):
    p = subprocess.run([str(bindir / name), *map(str, args)], cwd=cwd,
                       input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, timeout=20)
    if p.returncode != status:
        raise AssertionError(f"{name} {args}: {p.returncode} != {status}\n{p.stdout!r}\n{p.stderr!r}")
    return p.stdout

class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/redirect":
            self.send_response(302); self.send_header("Location", "/body"); self.end_headers()
        elif self.path == "/chunk":
            self.send_response(200); self.send_header("Transfer-Encoding", "chunked"); self.end_headers()
            self.wfile.write(b"3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n")
        elif self.path == "/body":
            self.send_response(200); self.send_header("Content-Length", "6"); self.end_headers()
            self.wfile.write(b"abcdef")
        else:
            self.send_error(404)
    def do_HEAD(self):
        self.send_response(200); self.send_header("Content-Length", "6"); self.end_headers()
    def log_message(self, *args):
        pass

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "src").mkdir()
    (root / "src" / "nested").mkdir()
    (root / "src" / "a.txt").write_text("Alpha\nbeta\n")
    (root / "src" / "nested" / "b.txt").write_text("BETA\n")
    (root / "src" / "link").symlink_to("a.txt")
    run("cp", "-a", "src", "copy", cwd=root)
    assert (root / "copy" / "link").is_symlink()
    assert (root / "copy" / "nested" / "b.txt").read_text() == "BETA\n"
    run("cp", "-R", "src", "src/nested/inside", cwd=root, status=1)
    run("cp", "src/a.txt", "src/a.txt", cwd=root, status=1)
    run("cp", "-P", "src/link", "link-copy", cwd=root)
    assert (root / "link-copy").is_symlink()
    run("chmod", "-R", "u=rwX,go=", "copy", cwd=root)
    assert (root / "copy/a.txt").stat().st_mode & 0o777 == 0o600
    run("chmod", "a+r", "copy/link", cwd=root)
    assert (root / "copy/a.txt").stat().st_mode & 0o777 == 0o644
    run("chown", f"{os.getuid()}:{os.getgid()}", "copy/a.txt", cwd=root)
    run("mv", "copy", "moved", cwd=root)
    assert (root / "moved/a.txt").exists()
    assert run("grep", "-ri", "beta", "src", cwd=root).count(b"beta") == 1
    assert b"src/nested/b.txt" in run("find", "src", "-type", "f", "-iname", "*.TXT", cwd=root)
    assert run("find", "src", "-name", "a.txt", "-exec", "echo", "{}", ";", cwd=root) == b"src/a.txt\n"
    assert run("cat", "-n", "src/a.txt", cwd=root).endswith(b"beta\n")
    assert run("echo", "-ne", r"a\nb", cwd=root) == b"a\nb"
    assert b"a.txt" in run("ls", "-lh", "src", cwd=root)
    run("tar", "-czf", "a.tar.gz", "src", cwd=root)
    run("tar", "-czf", "src/inside.tar.gz", "src", cwd=root)
    with tarfile.open(root / "src/inside.tar.gz") as archive:
        assert "src/inside.tar.gz" not in archive.getnames()
    (root / "self").write_bytes(b"original")
    run("tar", "-cf", "self", "self", cwd=root, status=1)
    assert (root / "self").read_bytes() == b"original"
    damaged = bytearray((root / "a.tar.gz").read_bytes()); damaged[-8] ^= 1
    (root / "damaged.gz").write_bytes(damaged)
    run("tar", "-tzf", "damaged.gz", cwd=root, status=1)
    with tarfile.open(root / "a.tar.gz") as archive:
        assert archive.extractfile("src/a.txt").read() == b"Alpha\nbeta\n"
    (root / "out").mkdir()
    run("tar", "-xzf", "../a.tar.gz", cwd=root / "out")
    assert (root / "out/src/link").is_symlink()
    with tarfile.open(root / "python.tar", "w", format=tarfile.USTAR_FORMAT) as archive:
        info = tarfile.TarInfo("file"); info.size = 3
        archive.addfile(info, io.BytesIO(b"xyz"))
    run("tar", "-xf", "../python.tar", cwd=root / "out")
    assert (root / "out/file").read_bytes() == b"xyz"
    with tarfile.open(root / "unsafe.tar", "w", format=tarfile.USTAR_FORMAT) as archive:
        info = tarfile.TarInfo("../escape"); info.size = 1
        archive.addfile(info, io.BytesIO(b"x"))
    run("tar", "-xf", "../unsafe.tar", cwd=root / "out", status=1)
    assert not (root / "escape").exists()
    payload = (bytes(range(256)) * 400) + os.urandom(32768)
    packed = run("gzip", "-c", data=payload)
    assert gzip.decompress(packed) == payload
    assert run("gzip", "-dc", data=gzip.compress(payload) + gzip.compress(b"tail")) == payload + b"tail"
    run("gzip", "-t", data=packed[:-4], status=1)
    (root / "input").write_bytes(payload)
    (root / "input.gz").write_bytes(b"old")
    run("gzip", "-f", "input", cwd=root)
    assert gzip.decompress((root / "input.gz").read_bytes()) == payload
    run("gzip", "-df", "input.gz", cwd=root)
    assert (root / "input").read_bytes() == payload
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
    try:
        url = f"http://127.0.0.1:{server.server_port}"
        assert run("curl", "-L", url + "/redirect") == b"abcdef"
        assert run("curl", url + "/chunk") == b"abcdef"
        assert b"200" in run("curl", "-I", url + "/body")
        run("curl", "-f", url + "/missing", status=1)
        run("wget", "-O", "download", url + "/body", cwd=root)
        assert (root / "download").read_bytes() == b"abcdef"
        (root / "download").write_bytes(b"old data")
        run("wget", "-q", "-O", "download", url + "/body", cwd=root)
        assert (root / "download").read_bytes() == b"abcdef"
        run("wget", "-q", url + "/body", cwd=root)
        run("wget", "-q", url + "/body", cwd=root)
        assert (root / "body").read_bytes() == (root / "body.1").read_bytes() == b"abcdef"
    finally:
        server.shutdown(); server.server_close(); thread.join()
    run("mkdir", "-p", "d/e/f", cwd=root)
    run("rmdir", "-p", "d/e/f", cwd=root)
    run("rm", "-r", "moved", cwd=root)
print("Core commands: files, permissions, find, grep, archives, gzip, HTTP PASS")
