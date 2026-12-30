"""Exercise the native status host with a real bus, watcher and input events."""
from pathlib import Path
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0,str(Path(__file__).parent))
from host_session_bus_test import Client

def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0));return s.getsockname()[1]

def main(bus_bin,watcher_bin,host_bin,desktop_bin):
    with tempfile.TemporaryDirectory(prefix="kilons-status-") as tmp:
        root=Path(tmp);fb=root/"fb";fb.write_bytes(bytes(640*480*4))
        fifo=root/"input";os.mkfifo(fifo,0o600);device=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        ports=set()
        while len(ports)<3:ports.add(port())
        bus_port,screen_port,wl_port=ports
        env=dict(os.environ,KILONS_DBUS_TEST_PORT=str(bus_port),KILONS_TEST_PORT=str(screen_port),
            KILONS_TEST_WAYLAND_PORT=str(wl_port),KILONS_TEST_RUNTIME=tmp,HOME=tmp,
            KILONS_TEST_SOCKET=str(root/"socket"),KILONS_TEST_FB=str(fb),KILONS_TEST_INPUT=str(fifo))
        procs=[];item=None
        def wait(fn,label):
            for _ in range(500):
                v=fn()
                if v:return v
                if any(p.poll() is not None for p in procs):break
                time.sleep(.02)
            raise AssertionError(label+"\n"+(root/"log").read_text(errors="replace"))
        try:
            with (root/"log").open("wb") as log:
                procs.append(subprocess.Popen([bus_bin,str(bus_port)],env=env,stdout=log,stderr=log))
                def connect():
                    nonlocal item
                    try:item=Client(bus_port);return True
                    except ConnectionRefusedError:return False
                wait(connect,"bus")
                procs.append(subprocess.Popen([watcher_bin],env=env,stdout=log,stderr=log))
                def owned(name):
                    r=item.call("NameHasOwner","s",(name,))
                    return bool(struct.unpack_from("<I",r[3])[0])
                wait(lambda:owned("org.kde.StatusNotifierWatcher"),"watcher")
                procs.append(subprocess.Popen([desktop_bin],env=env,stdout=log,stderr=log))
                wait(lambda:any(fb.read_bytes()[:1024]),"desktop")
                procs.append(subprocess.Popen([host_bin],env=env,stdout=log,stderr=log))
                def call(member,sig,args):
                    seq=item.send(1,[(1,"o","/StatusNotifierWatcher"),(2,"s","org.kde.StatusNotifierWatcher"),
                        (3,"s",member),(6,"s","org.kde.StatusNotifierWatcher")],sig,args)
                    return item.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)
                def host_ready():
                    seq=item.send(1,[(1,"o","/StatusNotifierWatcher"),(2,"s","org.freedesktop.DBus.Properties"),
                        (3,"s","Get"),(6,"s","org.kde.StatusNotifierWatcher")],"ss",
                        ("org.kde.StatusNotifierWatcher","IsStatusNotifierHostRegistered"))
                    r=item.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)
                    return r[0]==2 and len(r[3])>=8 and struct.unpack_from("<I",r[3],4)[0]==1
                wait(host_ready,"host registration")
                assert call("RegisterStatusNotifierItem","s",("/StatusNotifierItem",))[0]==2
                wait(lambda:b"window created Status area" in (root/"log").read_bytes(),"status window")
                time.sleep(.15)
                os.write(device,struct.pack("<QHHi",0,1,28,1)+struct.pack("<QHHi",0,1,28,0))
                activated=item.receive(lambda m:m[0]==1 and m[2].get(3)=="Activate")
                assert activated[2][1]=="/StatusNotifierItem"
                print("StatusNotifier host registration, display and activation PASS")
        finally:
            if item:item.close()
            for p in reversed(procs):
                if p.poll() is None:p.terminate()
                try:p.wait(timeout=3)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            os.close(device)
if __name__=="__main__":main(*sys.argv[1:])
