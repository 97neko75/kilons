"""Behavior tests for the independently implemented pksh extensions."""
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
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    env = {**os.environ, "HOME": directory, "HISTFILE": str(root / "history"),
           "LC_ALL": "C", "PATH": "/usr/bin:/bin"}
    cases = [
        "shopt -s expand_aliases\nalias a='printf \"%s\\n\" '\nalias b=hello\na b\n",
        "shopt -s expand_aliases\nalias a='echo one'\na\nunalias a\n",
        "x=outer; f() { local x=inner; g; echo \"$x\"; }; "
        "g() { local x=deep; echo \"$x\"; }; f; echo \"$x\"",
        "f() { local -a a=(one 'two words'); printf '<%s>\\n' \"${a[@]}\"; }; f",
        "a=(one 'two words' [5]=six); a+=(seven); "
        "printf '<%s>\\n' \"${a[@]}\"; echo \"${#a[@]}\" \"${!a[@]}\"",
        "a=(one two); a=temporary /bin/true; printf '%s:%s\\n' \"${a[0]}\" \"${a[1]}\"",
        "a=([3]=three); a[5]=five; echo \"${a[3]}:${a[5]}:${#a[@]}\"",
        "x=2; ((x+=3, x*=2)); echo \"$x\"; echo $((0 && 1/0)) $((1 ? 9 : 1/0))",
        "for ((i=0;i<4;i++)); do printf '%s ' \"$i\"; done; echo",
        "for ((i=3; i>0; --i)) do echo \"$i\"; done",
        "x=0; while ((x<3)); do ((x++)); done; echo \"$x\"",
        "echo $((16#ff)) $((2#1010)) $((1+2*3)) $((~0))",
        "echo $((2**3**2)) $((0**0)) $((3**5))",
        "x=foobar; [[ $x == foo* && $x =~ ^foo(bar|baz)$ ]] && echo yes || echo no",
        "x=abc123; [[ $x =~ ^([a-z]+)([0-9]+)$ ]]; "
        "printf '%s:%s:%s\\n' \"@{BASH_REMATCH[0]}\" \"@{BASH_REMATCH[1]}\" \"@{BASH_REMATCH[2]}\"",
        "x='a.b'; [[ $x =~ \"a.b\" ]] && echo yes; [[ axb =~ \"a.b\" ]] || echo literal",
        "[[ ! -z x && ( 3 -gt 2 || 1 -eq 0 ) ]] && echo yes",
        "for x in a b c; do case $x in a) echo A ;& b) echo B ;;& c) echo C ;; esac; done",
        "printf '<%s>\\n' $'a\\nb' {01..05..2} a{b,c}{1,2}",
        "v=abcdef; echo \"${v:1:3}\" \"${v/ab/XY}\" \"${v^^}\" \"${v,}\"",
        "v=hello; name=v; echo \"${!name}\"",
        "mapfile -t a <<'END'\none\ntwo words\nEND\nprintf '<%s>\\n' \"${a[@]}\"",
        "read -r a b <<'END'\nx y z\nEND\nprintf '%s:%s\\n' \"$a\" \"$b\"",
        "read -d : -r a <<'END'\na b:c\nEND\nprintf '<%s>\\n' \"$a\"",
        "read -n 3 a <<'END'\nabcdef\nEND\necho \"$a\"",
        "printf -v x '%s:%d' hi 42; echo \"$x\"",
        "printf '%q\\n' 'two words' '' plain",
        "echo -n hello; echo -e '\\nworld'",
        "set -e; false && echo no; echo yes",
        "set -e; if false; then echo no; fi; echo yes",
        "shopt -s nullglob; printf '<%s>\\n' no-such-file-*; "
        "set -- no-such-file-*; echo \"$#\"",
        "shopt -s failglob; echo no-such-file-*",
        "set -x; x=1; echo \"$x\"; set +x",
        "f() { :; }; type -t if echo f /bin/sh; type -p echo f; type -tf echo",
        "set -u; echo \"$missing\"; echo no",
        "printf '%s\\n' hi <<< unused",
        "printf '%s\\n' one two | cat",
    ]
    for source in cases:
        actual = subprocess.run([shell, "-c", source], cwd=root, env=env,
                                capture_output=True, timeout=8)
        ref = subprocess.run(["bash", "--noprofile", "--norc", "-c", source],
                             cwd=root, env=env, capture_output=True, timeout=8)
        assert (actual.returncode, actual.stdout) == (ref.returncode, ref.stdout), (
            source, (actual.returncode, actual.stdout, actual.stderr),
            (ref.returncode, ref.stdout, ref.stderr))
    (root / "physical" / "child").mkdir(parents=True)
    (root / "link").symlink_to(root / "physical", target_is_directory=True)
    for source in (
        'cd link/child; cd ..; pwd; pwd -P; cd -; pwd -L',
        'CDPATH=physical; cd child; pwd; cd -',
        'cd link; cd -P child; pwd -P',
    ):
        actual = subprocess.run([shell, "-c", source], cwd=root, env=env,
                                capture_output=True, timeout=5)
        ref = subprocess.run(["bash", "--noprofile", "--norc", "-c", source],
                             cwd=root, env=env, capture_output=True, timeout=5)
        assert (actual.returncode, actual.stdout) == (ref.returncode, ref.stdout), (
            source, actual, ref)
    source = root / "source file"
    source.write_text('echo "$1:$2"\n')
    actual = subprocess.run([shell, "-c", '. "./source file" one "two words"'],
                            cwd=root, env=env, capture_output=True, timeout=5)
    assert (actual.returncode, actual.stdout) == (0, b"one:two words\n"), actual
    actual = subprocess.run([shell, "-c",
        'declare -a a=([2]="two words" [8]=eight); declare -p a; '
        's=$(declare -p a); unset a; eval "$s"; printf "<%s>\\n" "${a[@]}"'],
        cwd=root, env=env, capture_output=True, timeout=5)
    assert actual.returncode == 0 and actual.stdout.endswith(b"<two words>\n<eight>\n"), actual
    # Interactive history expansion, persistence and editing through a real PTY.
    master, slave = pty.openpty()
    try:
        tty.setraw(slave)
        def terminal():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        child = subprocess.Popen([shell], stdin=slave, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, cwd=root, env={**env, "PS1": "test$ "},
                                 preexec_fn=terminal, bufsize=0)
        def until(marker):
            data = b""
            deadline = time.monotonic() + 6
            while marker not in data and time.monotonic() < deadline:
                ready, _, _ = select.select([child.stdout], [], [], deadline-time.monotonic())
                if ready:
                    chunk = os.read(child.stdout.fileno(), 4096)
                    if not chunk:
                        break
                    data += chunk
            assert marker in data, (marker, data)
            return data
        until(b"test$ ")
        os.write(master, b"echo history-ok\n")
        until(b"\nhistory-ok\ntest$ ")
        os.write(master, b"!!\n")
        until(b"\nhistory-ok\ntest$ ")
        os.write(master, b"echo !$\n")
        until(b"\nhistory-ok\ntest$ ")
        os.write(master, b"!!:p\n")
        until(b"test$ ")
        os.write(master, b"exit\n")
        assert child.wait(timeout=5) == 0
        assert "echo history-ok" in (root / "history").read_text()
    finally:
        if 'child' in locals() and child.poll() is None:
            child.kill()
            child.wait()
        os.close(master)
        os.close(slave)
print(f"pksh extensions: {len(cases)} Bash comparisons, source, declarations and PTY history PASS")
