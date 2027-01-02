#!/usr/bin/env python3
"""Exercise vi through a real pseudo-terminal on the build host."""
import argparse
import fcntl
import os
from pathlib import Path
import pty
import select
import signal
import struct
import subprocess
import tempfile
import termios
import threading
import time


class Session:
    def __init__(self, program, *args, size=(24, 80)):
        self.master, self.slave = pty.openpty()
        fcntl.ioctl(self.slave, termios.TIOCSWINSZ, struct.pack("HHHH", *size, 0, 0))
        self.original = termios.tcgetattr(self.slave)
        self.proc = subprocess.Popen([str(program), *map(str, args)], stdin=self.slave,
                                     stdout=self.slave, stderr=self.slave,
                                     start_new_session=True, close_fds=True)
        self.output = bytearray()
        self.done = threading.Event()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()
        self.wait(b"\x1b[")
        self.wait_raw()

    def _read(self):
        while not self.done.is_set():
            try:
                if select.select([self.master], [], [], .05)[0]:
                    data = os.read(self.master, 65536)
                    if not data:
                        return
                    self.output.extend(data)
            except OSError:
                return

    def wait(self, marker, timeout=5):
        deadline = time.monotonic() + timeout
        while marker not in self.output and time.monotonic() < deadline:
            if self.proc.poll() is not None:
                break
            time.sleep(.01)
        assert marker in self.output, (marker, bytes(self.output[-600:]), self.proc.poll())

    def wait_raw(self):
        deadline = time.monotonic() + 5
        while termios.tcgetattr(self.slave)[3] & termios.ICANON:
            assert self.proc.poll() is None and time.monotonic() < deadline
            time.sleep(.01)

    def keys(self, data, delay=.06):
        os.write(self.master, data)
        time.sleep(delay)

    def cmd(self, command):
        self.keys(b":" + command.encode() + b"\n")

    def esc(self):
        self.keys(b"\x1b", .16)

    def finish(self, code=0):
        actual = self.proc.wait(timeout=6)
        assert actual == code, (actual, bytes(self.output[-600:]))
        assert termios.tcgetattr(self.slave) == self.original, "terminal mode not restored"

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        self.done.set()
        self.reader.join(timeout=1)
        os.close(self.master)
        os.close(self.slave)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("vi", type=Path)
    args = parser.parse_args()
    vi = args.vi.resolve()
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        f = d / "edit.txt"
        f.write_bytes(b"alpha beta\nsecond line\nlast")
        with Session(vi, f) as s:
            s.keys(b"dd")
            s.keys(b"u")
            s.keys(b"\x12")
            s.keys(b"u")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"alpha beta\nsecond line\nlast"
        cases += 1

        f.write_bytes(b"one one\none two\n")
        with Session(vi, f) as s:
            s.cmd("set number autoindent expandtab tabstop=4 shiftwidth=2")
            s.cmd("%s/one/ONE/g")
            s.wait(b"3 substitutions")
            s.keys(b"G0A!")
            s.esc()
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"ONE ONE\nONE two!\n", f.read_bytes()
        cases += 1

        f.write_bytes(b"abc def\nsecond\nthird\n")
        with Session(vi, f) as s:
            s.keys(b"dw")
            s.keys(b"p")
            s.keys(b"u")
            s.keys(b"\x12")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"dabc ef\nsecond\nthird\n", f.read_bytes()
        cases += 1

        f.write_bytes(b"start\nend\n")
        with Session(vi, f) as s:
            s.keys(b"Go")
            s.keys(b"added\nnext")
            s.esc()
            s.keys(b"u")
            s.keys(b"\x12")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"start\nend\nadded\nnext\n", f.read_bytes()
        cases += 1

        f.write_bytes(b"one two three\n")
        with Session(vi, f) as s:
            s.keys(b"dw.")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"three\n", f.read_bytes()
        cases += 1

        f.write_bytes(b"first\nneedle one\nneedle two\n")
        with Session(vi, f) as s:
            s.keys(b"/needle\n")
            s.keys(b"n")
            s.keys(b"0rX")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"first\nneedle one\nXeedle two\n", f.read_bytes()
        cases += 1

        f.write_bytes(b"old\n")
        f.chmod(0o640)
        alias = d / "alias"
        alias.symlink_to(f.name)
        with Session(vi, alias) as s:
            s.keys(b"iNEW")
            s.esc()
            s.cmd("q")
            s.wait(b"No write since last change")
            s.cmd("wq")
            s.finish()
        assert alias.is_symlink() and f.read_bytes() == b"NEWold\n"
        assert f.stat().st_mode & 0o777 == 0o640
        assert not list(d.glob(".vi-*"))
        cases += 1

        f.write_bytes(b"original\n")
        with Session(vi, "-R", f) as s:
            s.keys(b"iX")
            s.esc()
            s.cmd("w")
            s.wait(b"Read-only mode")
            s.cmd("q!")
            s.finish()
        assert f.read_bytes() == b"original\n"
        cases += 1

        first, second = d / "first", d / "second"
        first.write_bytes(b"one\n")
        second.write_bytes(b"two\n")
        with Session(vi, first, second) as s:
            s.cmd("next")
            s.wait(b"second")
            s.keys(b"i!")
            s.esc()
            s.cmd("wq")
            s.finish()
        assert first.read_bytes() == b"one\n" and second.read_bytes() == b"!two\n"
        cases += 1

        f.write_bytes("中文 abc\n".encode())
        with Session(vi, f, size=(12, 32)) as s:
            s.keys(b"lx")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == "中 abc\n".encode()
        cases += 1

        f.write_bytes(b"red blue\nred green\n")
        with Session(vi, f) as s:
            s.cmd(r"%s/\(red\) \([a-z]*\)/\2 \1/g")
            s.wait(b"2 substitutions")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"blue red\ngreen red\n"
        cases += 1

        f.write_bytes(b"first\nsecond\n")
        extra = d / "extra"
        extra.write_bytes(b"inserted\n")
        with Session(vi, f) as s:
            s.cmd("r " + str(extra))
            s.keys(b"u")
            s.keys(b"\x12")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"first\ninserted\nsecond\n"
        cases += 1

        f.write_bytes(b"first\nsecond\n")
        with Session(vi, f) as s:
            s.keys(b"ccchanged")
            s.esc()
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"changed\nsecond\n"
        cases += 1

        f.write_bytes(b"original")
        with Session(vi, f) as s:
            s.keys(b"ix")
            s.esc()
            f.write_bytes(b"external change")
            s.cmd("w")
            s.wait(b"File changed on disk")
            s.cmd("q!")
            s.finish()
        assert f.read_bytes() == b"external change"
        cases += 1

        f.write_bytes(b"no newline")
        with Session(vi, f) as s:
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"no newline"
        cases += 1

        f.write_bytes(b"one\ntwo\nthree\nfour\n")
        with Session(vi, f) as s:
            s.keys(b"Gdgg")
            s.keys(b"u")
            s.keys(b"2GyyGp")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"one\ntwo\nthree\nfour\ntwo\n"
        cases += 1

        f.write_bytes(b"abc\ndef\n")
        with Session(vi, f) as s:
            s.keys(b"\x1b[B\x1b[H")
            s.keys(b"x")
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"abc\nef\n"
        cases += 1

        f.write_bytes(b"one\ntwo\n")
        with Session(vi, f) as s:
            s.keys(b"iX")
            s.proc.send_signal(signal.SIGINT)
            time.sleep(.12)
            s.cmd("wq")
            s.finish()
        assert f.read_bytes() == b"Xone\ntwo\n"
        cases += 1

        f.write_bytes(b"unchanged\n")
        with Session(vi, f) as s:
            s.proc.send_signal(signal.SIGTERM)
            s.finish(128 + signal.SIGTERM)
        assert f.read_bytes() == b"unchanged\n"
        cases += 1

    print(f"vi PTY PASS ({cases} sessions)")


if __name__ == "__main__":
    main()
