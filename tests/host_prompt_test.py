"""Exercise the default prompt and editing on a controlling pseudo-terminal."""
import os
import fcntl
import pty
import select
import subprocess
import sys
import tempfile
import termios
import time

shell=os.path.abspath(sys.argv[1])
with tempfile.TemporaryDirectory() as directory:
    master,slave=pty.openpty()
    def setup():
        os.setsid()
        fcntl.ioctl(0,termios.TIOCSCTTY,0)
    env={**os.environ,"TERM":"xterm","NO_COLOR":"1"}
    env.pop("PS1",None)
    p=subprocess.Popen([shell],stdin=slave,stdout=slave,stderr=slave,
                       cwd=directory,env=env,preexec_fn=setup)
    buffered=bytearray()
    def wait(needle):
        end=time.monotonic()+5
        while needle not in buffered and time.monotonic()<end:
            if select.select([master],[],[],.1)[0]:
                try: buffered.extend(os.read(master,4096))
                except OSError: break
        assert needle in buffered,(needle,buffered)
        stop=buffered.index(needle)+len(needle)
        data=bytes(buffered[:stop])
        del buffered[:stop]
        return data
    try:
        prompt=b"]# " if os.geteuid()==0 else b"]$ "
        data=wait(prompt)
        assert b"@" in data and b"\x1b[" not in data,data
        os.write(master,b"echo unique-marker\n")
        wait(b"\r\nunique-marker\r\n")
        # The shell restores canonical mode while executing commands. Wait for
        # the next prompt before sending control characters to the editor.
        wait(prompt)
        os.write(master,b"\x12unique-marker")
        wait(b"(reverse-i-search)")
        os.write(master,b"\n")
        wait(b"\r\nunique-marker\r\n")
        wait(prompt)
        os.write(master,b"echo bad\x01\x0bexit\n")
        assert p.wait(timeout=5)==0
    finally:
        if p.poll() is None:p.kill();p.wait()
        os.close(master);os.close(slave)
print("pksh default prompt, history search and line editing PASS")
