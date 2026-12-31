"""Exercise command administration and programmable completion in pksh."""
import fcntl
import os
from pathlib import Path
import pty
import select
import subprocess
import sys
import tempfile
import termios
import time
import tty

shell = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    env = {**os.environ, "HOME": tmp, "HISTFILE": str(root / "history"),
           "PATH": "/usr/bin:/bin", "LC_ALL": "C", "PS1": "pksh-test$ "}

    cases = [
        "compgen -b pri",
        "compgen -A keyword wh",
        "f() { :; }; compgen -A function f",
        "shopt -s expand_aliases\nalias zztest='echo hi'\ncompgen -A alias zz",
        "foo=bar; compgen -A variable foo",
        "export foo_exported=1; compgen -A export foo_exported",
        "compgen -W 'start stop restart' st",
        "compgen -W 'one two' -P pre- -S : t",
        "compgen -W 'alpha beta' -X 'a*'",
        "compgen -W 'alpha beta' -X '!a*'",
        "compgen -W 'one two' z; echo $?",
        "compgen -C 'printf \"%s\\n\"' abc",
        "f() { COMPREPLY=(one two); return 1; }; compgen -F f o",
        "enable -n echo; type -t echo; enable echo; type -t echo",
        "builtin printf '%s\\n' ok; builtin missing_builtin; echo $?",
        "builtin command -v printf; builtin exec /bin/echo exec-ok",
        "hash -p /tmp/test-target sample; hash -t sample; hash -d sample; "
        "hash -t sample 2>/dev/null; echo $?",
        "kill -l 137; kill -l SIGTERM; kill -l 0",
        "kill -0 $$; echo $?",
        "(ulimit -Sn 64; ulimit -Sn); (ulimit -Sf 10; ulimit -Sf)",
        "complete -W foo svc; complete -r svc; complete -p svc 2>/dev/null; echo $?",
        "complete -W foo svc; compopt -o nospace svc; compopt svc",
        "compgen -C 'printf \"<%s>\\n\" \"$@\"' abc",
    ]
    for source in cases:
        actual = subprocess.run([shell, "-c", source], cwd=root, env=env,
                                capture_output=True, timeout=8)
        reference = subprocess.run(["bash", "--noprofile", "--norc", "-c", source],
                                   cwd=root, env=env, capture_output=True, timeout=8)
        assert (actual.returncode, actual.stdout) == (reference.returncode, reference.stdout), (
            source, actual.returncode, actual.stdout, actual.stderr,
            reference.returncode, reference.stdout, reference.stderr)

    # Cached paths and serialized completion rules are usable after creation.
    program = root / "tool"
    program.write_text("#!/bin/sh\nprintf 'tool:%s\\n' \"$1\"\n")
    program.chmod(0o755)
    source = ('hash -p ./tool chosen; chosen hello; '
              'complete -o nospace -W "start stop" service; '
              'rule=$(complete -p service); complete -r service; eval "$rule"; '
              'complete -p service; hash -r')
    result = subprocess.run([shell, "-c", source], cwd=root, env=env,
                            capture_output=True, timeout=8)
    assert result.returncode == 0 and result.stdout.startswith(b"tool:hello\ncomplete -o nospace "), result
    (root / "folder").mkdir()
    (root / "file.txt").touch()
    result = subprocess.run([shell, "-c",
        "compgen -d fo; compgen -f file; compgen -G 'file.*'"],
        cwd=root, env=env, capture_output=True, timeout=8)
    assert (result.returncode, result.stdout) == (0, b"folder\nfile.txt\nfile.txt\n"), result

    # Use the actual line editor and registered completion functions.
    master, slave = pty.openpty()
    child = None
    try:
        tty.setraw(slave)
        def terminal():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        child = subprocess.Popen([shell], stdin=slave, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, cwd=root, env=env,
                                 preexec_fn=terminal, bufsize=0)
        def until(marker):
            data = b""
            deadline = time.monotonic() + 6
            while marker not in data and time.monotonic() < deadline:
                ready, _, _ = select.select([child.stdout], [], [], max(0, deadline-time.monotonic()))
                if ready:
                    chunk = os.read(child.stdout.fileno(), 4096)
                    if not chunk:
                        break
                    data += chunk
            assert marker in data, (marker, data)
            return data
        until(b"pksh-test$ ")
        os.write(master, b"complete -W 'start stop' svc\n")
        until(b"pksh-test$ ")
        os.write(master, b"svc sta\t")
        until(b"svc start ")
        os.write(master, b"\x01\x0b")  # Home, then kill the line.
        until(b"pksh-test$ ")
        os.write(master, b"f() { COMPREPLY=(unique); }; complete -F f svc\n")
        until(b"pksh-test$ ")
        os.write(master, b"svc uni\t")
        until(b"svc unique ")
        os.write(master, b"\x01\x0b")
        until(b"pksh-test$ ")
        os.write(master, b'f() { compopt -o nospace; COMPREPLY=("$1-$2-$COMP_CWORD"); }; complete -F f svc\n')
        until(b"pksh-test$ ")
        os.write(master, b"svc ab\t")
        until(b"svc svc-ab-1")
        os.write(master, b"\x01\x0b")
        until(b"pksh-test$ ")
        os.write(master, b"complete -o nospace -W 'value' svc\n")
        until(b"pksh-test$ ")
        os.write(master, b"svc val\t")
        data = until(b"svc value")
        assert b"svc value " not in data, data
        os.write(master, b"\x01\x0b")
        until(b"pksh-test$ ")
        os.write(master, b"echo fc-test\n")
        until(b"fc-test\npksh-test$ ")
        os.write(master, b"fc -s fc-test=fc-replayed echo\n")
        until(b"fc-replayed\npksh-test$ ")
        os.write(master, b"exit\n")
        assert child.wait(timeout=5) == 0
    finally:
        if child is not None and child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)
print(f"pksh commands: {len(cases)} Bash comparisons, cache and PTY completion/history PASS")
