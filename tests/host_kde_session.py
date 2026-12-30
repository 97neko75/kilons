"""Real Qt/KF6 application on the hosted kilons compositor and session bus."""
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time

def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0))
        return s.getsockname()[1]

def main(desktop, app, plugins, bus, notify, notifyrc):
    with tempfile.TemporaryDirectory(prefix="kilons-kde-") as tmp:
        root=Path(tmp)
        fb=root/"fb";fb.write_bytes(bytes(640*480*4))
        fifo=root/"input";os.mkfifo(fifo,0o600)
        device=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        data=root/"share";(data/"applications").mkdir(parents=True)
        (data/"applications/kilons-terminal.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Terminal\nExec=/bin/kgterm\n")
        (data/"knotifications6").mkdir()
        (data/"knotifications6/kilons-kde-session.notifyrc").write_bytes(Path(notifyrc).read_bytes())
        ports=set()
        while len(ports)<3:ports.add(port())
        screen_port,wayland_port,bus_port=ports
        env=dict(os.environ, HOME=tmp, XDG_CONFIG_HOME=str(root/"config"),
                 XDG_DATA_HOME=str(data),XDG_DATA_DIRS=str(data),XDG_CURRENT_DESKTOP="KDE",
                 KILONS_TEST_FB=str(fb),KILONS_TEST_INPUT=str(fifo),
                 KILONS_TEST_SOCKET=str(root/"socket"),KILONS_TEST_PORT=str(screen_port),
                 KILONS_TEST_RUNTIME=tmp,KILONS_TEST_WAYLAND_PORT=str(wayland_port),
                 KILONS_DBUS_TEST_PORT=str(bus_port),
                 QT_QPA_PLATFORM="kilons",QT_QPA_PLATFORM_PLUGIN_PATH=plugins,
                 QT_STYLE_OVERRIDE="Fusion",
                 DBUS_SESSION_BUS_ADDRESS=f"tcp:host=127.0.0.1,port={bus_port},family=ipv4")
        processes=[]
        def wait_for(predicate,label):
            end=time.monotonic()+15
            while time.monotonic()<end:
                if predicate():return
                if any(p.poll() is not None for p in processes):break
                time.sleep(.03)
            raise AssertionError(f"Timed out: {label}\n"+(root/"log").read_text(errors="replace"))
        try:
            with (root/"log").open("wb") as log:
                for args in ([bus,str(bus_port)],[desktop]):
                    processes.append(subprocess.Popen(args,env=env,stdout=log,stderr=log))
                wait_for(lambda: any(fb.read_bytes()[:1024]),"desktop pixels")
                processes.append(subprocess.Popen([notify],env=env,stdout=log,stderr=log))
                processes.append(subprocess.Popen([app,"--verify"],env=env,stdout=log,stderr=log))
                wait_for(lambda: b"KDE_SESSION_READY" in (root/"log").read_bytes(),"KDE Frameworks startup")
                line=next(s for s in (root/"log").read_text().splitlines() if s.startswith("KDE_SESSION_READY"))
                assert "config=KConfig" in line and "service=Terminal" in line, line
                assert "dbus=1" in line and "xmlgui=1" in line, line
                assert "count=1" in line, line
                config=root/"config/kilons-kde-sessionrc"
                wait_for(lambda:config.exists(),"KConfig persistence")
                assert "Framework=KConfig" in config.read_text(),config.read_text()
                wait_for(lambda: b"window created KDE Session" in (root/"log").read_bytes(),"KDE window")
                wait_for(lambda: b"KDE_DBUS_NOTIFY_READY" in (root/"log").read_bytes(),"QtDBus notification reply")
                wait_for(lambda: b"window created Notifications" in (root/"log").read_bytes(),"native notification window")
                wait_for(lambda: b"knotify: received KDE Frameworks" in (root/"log").read_bytes(),"KNotification delivery")
                print("KDE Frameworks KConfig / KService / KColorScheme / KXmlGui / KNotification / QtDBus / QPA host PASS")
        finally:
            for p in reversed(processes):
                if p.poll() is None:p.terminate()
                try:p.wait(timeout=4)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            os.close(device)

if __name__=="__main__":main(*sys.argv[1:])
