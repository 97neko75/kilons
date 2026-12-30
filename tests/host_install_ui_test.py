"""Check selection, cancellation and terminal restoration using a PTY."""
import os
import pty
import select
import subprocess
import sys
import termios
import time

binary = os.path.abspath(sys.argv[1])
subprocess.run([binary], check=True)
for keys, expected in ((b"2\n", b"2"), (b"\x1b[B\x1b[B\n", b"2"),
                       (b"\x1b[A\n", b"1"), (b"2\x7f3\n", b"3"),
                       (b"?\n", b"?"), (b"\n", b"")):
    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    process = subprocess.Popen([binary, "menu"], stdin=slave, stdout=slave, stderr=slave)
    output = bytearray()
    try:
        deadline = time.monotonic() + 5
        while b"Disk number (empty to cancel): " not in output:
            if time.monotonic() >= deadline:
                raise AssertionError("menu did not start")
            if select.select([master], [], [], .1)[0]:
                output.extend(os.read(master, 4096))
        os.write(master, keys)
        assert process.wait(timeout=5) == 0
        while select.select([master], [], [], 0)[0]:
            output.extend(os.read(master, 4096))
        assert b"selection=" + expected + b"\r\n" in output, output
        assert termios.tcgetattr(slave) == original, "terminal settings not restored"
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)
        os.close(slave)
p = subprocess.run([binary, "menu"], input=b"3\n", capture_output=True, check=True)
assert b"selection=3\n" in p.stdout, p.stdout
for answer, expected in ((b"y\n", 1), (b"Y\n", 1), (b"n\n", 0), (b"\n", 0),
                         (b"", 0), (b"yes\n", 0), (b"y" * 100 + b"\n", 0)):
    p = subprocess.run([binary, "confirm"], input=answer, capture_output=True, check=True)
    assert b"Continue? [y/N] " in p.stdout
    assert ("confirmed=%d" % expected).encode() in p.stdout, p.stdout
p = subprocess.run([binary, "warning"], capture_output=True, check=True)
assert b"/dev/disk0 already contains a partition table (GPT)." in p.stdout
assert b"Existing data will be overwritten." in p.stdout
print("Installer selection, confirmation, warnings and terminal restoration PASS")
