"""Test actual rootless Xwayland with the kilons X11 WM and Wayland server."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import socket
import struct
import subprocess
import tempfile
from host_xwayland_test import Frames, X11, stop, ROOT


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xwayland",default=os.environ.get("XWAYLAND") or shutil.which("Xwayland"))
    parser.add_argument("--cc",default=os.environ.get("CC","cc"))
    args=parser.parse_args()
    if not args.xwayland:parser.error("Xwayland not found")
    with tempfile.TemporaryDirectory(prefix="kilons-xwl-rootless-") as directory:
        tmp=Path(directory)
        exe=tmp/"server"
        subprocess.run([*shlex.split(args.cc),"-std=c11","-O2","-Wall","-Wextra","-Werror",
                        "-D_GNU_SOURCE",str(ROOT/"tests/host_xwayland_rootless_server.c"),
                        str(ROOT/"system/gui/xwayland_wm.c"),"-o",str(exe)],check=True)
        cookie=os.urandom(16)
        fields=(b"",b"",b"MIT-MAGIC-COOKIE-1",cookie)
        (tmp/"auth").write_bytes(struct.pack(">H",65535)+b"".join(
            struct.pack(">H",len(f))+f for f in fields))
        (tmp/"auth").chmod(0o600)
        ctl,sc=socket.socketpair()
        way,sw=socket.socketpair()
        wm,sm=socket.socketpair()
        listener=socket.socket()
        listener.bind(("127.0.0.1",0));listener.listen(4)
        address=listener.getsockname()
        server=xwl=client=frames=None
        with (tmp/"server.log").open("wb") as sl,(tmp/"xwl.log").open("wb") as xl:
            try:
                fds=(sc.fileno(),sw.fileno(),sm.fileno())
                server=subprocess.Popen([str(exe),*map(str,fds),cookie.hex()],
                                        pass_fds=fds,stdout=subprocess.PIPE,stderr=sl)
                sc.close();sw.close();sm.close()
                frames=Frames(server.stdout)
                env=os.environ.copy()
                for key in ("DISPLAY","WAYLAND_DISPLAY","XAUTHORITY","XDG_SESSION_TYPE"):
                    env.pop(key,None)
                env.update(WAYLAND_SOCKET=str(way.fileno()),XDG_RUNTIME_DIR=str(tmp))
                xwl=subprocess.Popen([args.xwayland,":0","-rootless","-shm","-noreset",
                                      "-auth",str(tmp/"auth"),"-wm",str(wm.fileno()),
                                      "-listenfd",str(listener.fileno())],
                                     pass_fds=(way.fileno(),wm.fileno(),listener.fileno()),
                                     env=env,stdout=xl,stderr=xl)
                way.close();wm.close();listener.close()
                client=X11(address,cookie)
                client.sync()
                procs=(("Xwayland",xwl),("kilons XWM",server))
                window,gc=client.resource(1),client.resource(2)
                client.create_window(window,40,35,180,100,0x182838)
                client.sync()
                frames.expect("mapped X11 window",[(2,2,0x182838)],procs,(180,100))
                client.create_gc(gc,window,0xd04030)
                client.fill(window,gc,10,12,50,30)
                client.sync()
                frames.expect("rootless drawing",[(2,2,0x182838),(10,12,0xd04030),
                              (59,41,0xd04030),(60,41,0x182838)],procs,(180,100))
                client.foreground(gc,0x27b05a)
                client.fill(window,gc,10,12,50,30)
                client.sync()
                frames.expect("rootless repaint",[(2,2,0x182838),(10,12,0x27b05a),
                              (59,41,0x27b05a),(60,41,0x182838)],procs,(180,100))
                print("Xwayland rootless XWM and Wayland pixel integration PASS")
            except Exception:
                for name in ("server.log","xwl.log"):
                    print(f"--- {name} ---\n{(tmp/name).read_text(errors='replace')[-6000:]}")
                raise
            finally:
                if client:client.close()
                stop(xwl);stop(server)
                if frames:frames.thread.join(timeout=2)
                if server and server.stdout:server.stdout.close()
                for s in (ctl,sc,way,sw,wm,sm,listener):s.close()


if __name__=="__main__":main()
