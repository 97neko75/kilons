#!/bin/bash
set -eu
test "$(id -u)" = 0 || { echo "Portage smoke test requires root" >&2; exit 1; }
export PATH=/usr/bin:/bin:/sbin
export ROOT=/tmp/portage-root PORTAGE_TMPDIR=/tmp/portage-tmp
mkdir -p "$ROOT" "$PORTAGE_TMPDIR"
python3 -c 'import os,sys,fcntl,zlib,ctypes,subprocess,socket,asyncio'
python3 - <<'CHECK'
import os
assert os.getpriority(os.PRIO_PROCESS, 0) == 0
assert os.nice(0) == 0
p = "/tmp/portage-ownership-check"
with open(p, "w") as f:
    f.write("ownership")
    os.fchown(f.fileno(), 250, 250)
assert (os.stat(p).st_uid, os.stat(p).st_gid) == (250, 250)
os.chown(p, 0, 0)
os.symlink(p, p + "-link")
os.lchown(p + "-link", 250, 250)
assert os.lstat(p + "-link").st_uid == 250 and os.stat(p).st_uid == 0
os.unlink(p + "-link")
os.unlink(p)
CHECK
echo "portage-guest: Python runtime PASS"
echo "portage-guest: ownership PASS"
/bin/emerge --pretend app-misc/kilons-hello
echo "portage-guest: resolver PASS"
/bin/emerge --oneshot sys-libs/kilons-base
echo "portage-guest: base install PASS"
/bin/emerge --oneshot =app-misc/kilons-hello-0.6.48
test -x "$ROOT/usr/bin/kilons-hello"
"$ROOT/usr/bin/kilons-hello"
echo "portage-guest: initial package PASS"
/bin/emerge --oneshot =app-misc/kilons-hello-0.6.48-r1
"$ROOT/usr/bin/kilons-hello"
echo "portage-guest: install and upgrade PASS"
