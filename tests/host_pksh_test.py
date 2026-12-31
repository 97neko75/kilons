"""Run the production shell source against host POSIX calls and real executables."""
import os
import fcntl
import termios
from pathlib import Path
import pty
import select
import time
import subprocess
import sys
import tempfile
import tty

shell = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(dir=shell.parent) as directory:
    root = Path(directory)
    def run(line, status=0):
        p = subprocess.run([shell, "-c", line], cwd=root, capture_output=True, timeout=5)
        assert p.returncode == status, (line,p.returncode,p.stderr)
        return p
    helper = root / "unregistered"
    helper.write_text("#!/bin/sh\nexec /bin/echo \"$@\"\n")
    helper.chmod(0o755)
    # A fresh name, installed after the shell was built, is found by PATH.
    script = 'export PATH=.:/bin\nunregistered "A B" "" | cat | cat > "out file"\necho C >> "out file"\n'
    p=subprocess.run([shell],input=script.encode(),cwd=root,capture_output=True,timeout=5)
    output = root / "out file"
    actual = output.read_bytes() if output.exists() else None
    assert (p.returncode, p.stdout, actual) == (0, b"", b"A B \nC\n"), (
        p.returncode, p.stdout, p.stderr, actual
    )
    assert run('cat < "out file"').stdout==b"A B \nC\n"
    assert run("./unregistered ok").stdout==b"ok\n"
    words = ["a"*80] + [str(i) for i in range(12)]
    assert run("echo " + " ".join(words) + " | cat").stdout == (" ".join(words)+"\n").encode()
    invalid=subprocess.run([shell],input=b"echo |\nexit\n",capture_output=True,timeout=5)
    assert invalid.returncode==0  # A newline after | continues the pipeline.
    incomplete=subprocess.run([shell],input=b"echo |\n",capture_output=True,timeout=5)
    assert incomplete.returncode==2
    run("not-a-pksh-command",127)
    # Background status survives automatic collection and is consumed once.
    assert run("command -v reap").stdout==b"reap\n"
    assert run("false & p=$!; sleep 0.05; reap > jobs; wait $p; echo $?; wait $p; echo $?").stdout==b"1\n127\n"
    assert run("set -- keep; set -f; echo unr* $1; set +f; echo unr*").stdout==b"unr* keep\nunregistered\n"
    assert run('set -a; KILONS_VAR=ok; set +a; /bin/sh -c \'echo "$KILONS_VAR"\'').stdout==b"ok\n"
    run("set -o pipefail; (exit 4) | (exit 7) | true",7)
    run("set -o pipefail; set +o pipefail; false | true")
    run("set -o badoption",2)
    assert run('set -Cf; echo "$-"; set +C; echo "$-"').stdout==b"Cf\nf\n"
    run("echo kept > locked; set -C; echo lost > locked",1)
    assert (root/"locked").read_text()=="kept\n"
    run("set -o noclobber; echo changed >| locked; echo more >> locked")
    assert (root/"locked").read_text()=="changed\nmore\n"
    run("/bin/false | /bin/true")
    run("/bin/true | /bin/false",1)
    run("echo no > bad |",2)
    assert not (root/"bad").exists()
    assert run("echo "+("x"*300)).stdout==b"x"*300+b"\n"
    run("echo "+("x"*65536),2)
    run('trap "echo invalid" KILL',1)
    # Run a representative portable subset against the host /bin/sh too.
    for line in [
        r'''set -- "a b" "" c; printf '<%s>\n' "$@"; shift; echo "$#"''',
        r'''unset absent; v=a/b/c; echo "${v##*/}" "${v%/*}" "${absent:-ok}"''',
        r'''x=0; while [ "$x" -lt 4 ]; do x=$((x+1)); if test "$x" = 2; then continue; fi; echo "$x"; done''',
        r'''echo "$((1+2*3))" "$((0 && (1/0)))" "$((4<<1))"''',
        r'''f() { case "$1" in a*|b*) printf %s "$1"; return 7 ;; *) return 2 ;; esac; }; v=$(f apple); echo "$?" "$v"''',
        r'''v=parent; (v=child; echo "$v"); echo "$v"; ! false && echo ok''',
        r'''x=before; x=after /bin/sh -c 'echo "$x"'; echo "$x"''',
        r'''printf 'a b\n' > data; read -r a b < data; echo "$a:$b"; echo file > data; echo terminal; cat data''',
        r'''{ echo out; echo err >&2; } 2>&1 > saved; cat saved''',
        r'''for x in a b c; do case "$x" in b) break ;; *) echo "$x" ;; esac; done''',
        r'''echo nested "$(echo "$(echo data)")"; false & pid=$!; wait "$pid"; echo "$?"''',
        """trap 'echo status=$?' EXIT; (echo inside); exit 7""",
        """trap 'v=ok; trap - USR1' USR1; kill -USR1 $$; echo $v; echo end""",
        """trap '' USR1; kill -USR1 $$; trap - USR1; echo alive""",
        """trap 'echo last' EXIT; trap - EXIT; echo no-trap""",
        """trap 'echo nested' EXIT; (trap 'echo sub' EXIT; echo fork); echo final""",
        """trap 'exit 5' EXIT; exit 3""",
        r'''set -- -abc -d value extra; while getopts abcd: opt; do echo "$opt:$OPTARG:$OPTIND"; done; echo "$OPTIND"''',
        r'''set -- -zz -a; while getopts :a: opt; do echo "$opt:$OPTARG:$OPTIND"; done''',
        r'''getopts :a var -a; echo "$var:$OPTIND"; OPTIND=1; getopts :a v -b; echo "$v:$OPTARG"''',
        r'''command -v true; command -v if; command -v /bin/cat; f() { echo ok; }; command -v f; command -v no_such_command; echo $?''',
        r'''echo() { printf 'function'; }; command echo 'builtin'; command -p true''',
        r'''touch ax ay; printf '%s\n' a[xy] "a*" ./a?''',
    ]:
        reference=subprocess.run(["/bin/sh", "-c", line], cwd=root, capture_output=True, timeout=5)
        actual=run(line, reference.returncode)
        assert actual.stdout==reference.stdout, (line, actual.stdout, reference.stdout, actual.stderr)
    for line in [
        "x=world\ncat <<END\nhello '$x' \"$(echo ok)\" $((2+3)) \\$x\nEND\n",
        "cat <<'END'\n$x $(echo x) \"foo\"\nEND\n",
        "cat <<-STOP\n\tone\n\t\ttwo\n\tSTOP\n",
        "IFS=' :' read a b <<'E'\na\\:c : b : \nE\necho \"$a|$b\"\n",
        "IFS=: read a b c <<'E'\none::three:four\nE\necho \"$a|$b|$c\"\n",
        "read a b <<'E'\n\\ a\\ b c\\ \nE\necho \"$a|$b\"\n",
        "read -r a b <<'E'\nx\\ y z\nE\necho \"$a|$b\"\n",
        "cat <<ONE <<TWO\nold\nONE\nnew\nTWO\n",
        "if true; then\ncat <<END | cat\n" + "x"*7000 + "\nEND\nfi\n",
        "read a b <<STOP\nleft right\nSTOP\necho \"$b:$a\"\n",
        "false && cat <<IGNORE\n$(touch forbidden)\nIGNORE\necho ok\n",
    ]:
        reference=subprocess.run(["/bin/sh"],input=line.encode(),cwd=root,capture_output=True,timeout=5)
        actual=subprocess.run([shell],input=line.encode(),cwd=root,capture_output=True,timeout=5)
        assert (actual.returncode,actual.stdout)==(reference.returncode,reference.stdout), (line[:90],actual.stdout[:90],reference.stdout[:90],actual.stderr)
    assert not (root/"forbidden").exists()
    run("cat <<MISSING\nbody\n",2)
    program=root/"control.sh"
    program.write_text('if test "$1" = ok\nthen\n  echo "$2"\nelse\n  exit 3\nfi\n')
    p=subprocess.run([shell,program,"ok","argument value"],cwd=root,capture_output=True,timeout=5)
    assert (p.returncode,p.stdout)==(0,b"argument value\n"),(p.returncode,p.stdout,p.stderr)
    # Drive completion, prompt expansion and editing after each prompt.
    master,slave=pty.openpty()
    try:
        def controlling_terminal():
            os.setsid()
            fcntl.ioctl(0,termios.TIOCSCTTY,0)
        p=subprocess.Popen([shell],stdin=slave,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                           cwd=root,preexec_fn=controlling_terminal,
                           env={**os.environ,"PS1":"pksh$ ","HISTFILE":""})
        def until(marker):
            result=b""
            deadline=time.monotonic()+5
            while marker not in result and time.monotonic()<deadline:
                ready,_,_=select.select([p.stdout],[],[],max(0,deadline-time.monotonic()))
                if ready:
                    chunk=os.read(p.stdout.fileno(),4096)
                    if not chunk:break
                    result+=chunk
            assert marker in result,(marker,result)
            return result
        until(b"pksh$ ")
        os.write(master,b"export PS1='[ok]$ '\n")
        until(b"[ok]$ ")
        os.write(master,b"echo unreg\t\n")
        result=until(b"\nunregistered\n")
        assert b"unregistered" in result,result
        os.write(master,b"bad\x01echo good\x05\n")
        result=until(b"\ngoodbad\n")
        assert b"goodbad" in result,result
        os.write(master,b"exit\n")
        assert p.wait(timeout=5)==0
    finally:
        if 'p' in locals() and p.poll() is None:p.kill();p.wait()
        os.close(master);os.close(slave)
    # Exercise the actual editing loop through a raw pseudo-terminal.
    master,slave=pty.openpty()
    try:
        tty.setraw(slave)
        def controlling_terminal():
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        p=subprocess.Popen([shell],stdin=slave,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                           cwd=root,preexec_fn=controlling_terminal,
                           env={**os.environ,"PS1":"pksh$ ","HISTFILE":""})
        os.write(master,b"pwd\necho ac\x1b[D\x1b[A\x1b[Bb\x1b[F > draft\nexit\n")
        stdout,stderr=p.communicate(timeout=5)
        assert p.returncode==0 and b"pksh$ " in stdout and (root/"draft").read_bytes()==b"abc\n",(stdout,stderr)
    finally:
        os.close(master);os.close(slave)
print("pksh syntax, expansion, functions, pipelines, here-documents, scripts and terminal editing PASS")
