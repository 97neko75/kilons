#!/usr/bin/env python3
"""Exercise selected upstream applets through the same dispatcher used on kilons."""
import base64
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
root = Path(__file__).resolve().parents[1]
names = (root / "ports/toybox/applets.txt").read_text().splitlines()
checks = 0

def run(args, data=b"", status=0, env=None):
    global checks
    p = subprocess.run([binary, *args], input=data, capture_output=True,
                       timeout=10, env=env)
    if p.returncode != status:
        raise AssertionError(f"{args}: status {p.returncode} != {status}; {p.stderr!r}")
    checks += 1
    return p.stdout

def expect(args, output, data=b"", status=0, env=None):
    actual = run(args, data, status, env)
    if actual != output:
        raise AssertionError(f"{args}: {actual!r} != {output!r}")

assert run(["--list"]).decode().splitlines() == sorted(names)
assert b"kilons" in run(["--version"])
assert b"unknown command" in subprocess.run(
    [binary, "no-such-applet"], capture_output=True).stderr
for name in names:
    if name not in ("true", "false"):
        assert b"usage:" in run([name, "--help"])
expect(["true", "anything"], b"")
expect(["false", "anything"], b"", status=1)
expect(["echo", "-n", "hello", "world"], b"hello world")
expect(["echo", "-e", r"a\tb"], b"a\tb\n")
expect(["printf", "%s:%02d\\n", "a", "3", "b", "4"], b"a:03\nb:04\n")
expect(["cat"], b"a\x00b\n", b"a\x00b\n")
expect(["head", "-n", "2"], b"one\ntwo\n", b"one\ntwo\nthree\n")
expect(["head", "-c", "3"], b"abc", b"abcdef")
expect(["wc", "-l"], b"2\n", b"a\nb\n")
assert run(["wc", "-w"], b"a b\nc\n").strip() == b"3"
expect(["uniq"], b"a\nb\n", b"a\na\nb\nb\n")
expect(["uniq", "-i"], b"A\nb\n", b"A\na\nb\n")
expect(["rev"], b"cba\nfed\n", b"abc\ndef\n")
expect(["tac"], b"b\na\n", b"a\nb\n")
expect(["basename", "/a/b.txt", ".txt"], b"b\n")
expect(["dirname", "/a/b", "x", "/"], b"/a\n.\n/\n")
expect(["printenv", "KILONS_TEST"], b"value\n", env={"KILONS_TEST": "value"})
expect(["printenv", "MISSING"], b"", status=1, env={})
expect(["base64"], base64.b64encode(b"hello world") + b"\n", b"hello world")
expect(["base64", "-d"], b"hello world", b"aGVsbG8gd29ybGQ=\n")
expect(["base32"], base64.b32encode(b"hello") + b"\n", b"hello")
expect(["base32", "-d"], b"hello", b"NBSWY3DP\n")
expect(["sleep", "0"], b"")
assert run(["uname", "-o"]) == b"kilons\n"
assert run(["pwd"]).strip() == os.fsencode(os.getcwd())
assert run(["strings"], b"\0hello\0abcd\0") == b"hello\nabcd\n"
with tempfile.TemporaryDirectory() as d:
    alias = Path(d) / "dirname"
    shutil.copy2(binary, alias)
    result = subprocess.run([str(alias), "/a/b"], capture_output=True, timeout=10)
    assert result.returncode == 0 and result.stdout == b"/a\n"
    a, b, c = (Path(d) / n for n in ("a", "b", "c"))
    a.write_bytes(b"a\nc\n")
    b.write_bytes(b"b\nc\n")
    expect(["cmp", "-s", str(a), str(a)], b"")
    expect(["cmp", "-s", str(a), str(b)], b"", status=1)
    expect(["comm", str(a), str(b)], b"a\n\tb\n\t\tc\n")
    expect(["tee", str(c)], b"xyz\n", b"xyz\n")
    assert c.read_bytes() == b"xyz\n"
    expect(["cat", str(a), str(b)], b"a\nc\nb\nc\n")
    assert run(["cat", str(Path(d) / "missing")], status=1) == b""
p = subprocess.Popen([binary, "yes", "test"], stdout=subprocess.PIPE,
                     stderr=subprocess.DEVNULL)
try:
    assert p.stdout.read(10) == b"test\ntest\n"
finally:
    p.terminate()
    p.wait(timeout=5)
    p.stdout.close()
print(f"Toybox hosted applets and dispatcher PASS ({checks} invocations; sync not executed)")
