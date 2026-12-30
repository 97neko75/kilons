"""Render Qt Quick through the kilons QPA plugin and inject a click."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
from host_qt_widgets import WIDTH, HEIGHT, marker_position, reserve_port

def main(desktop_bin,app,plugins):
    with tempfile.TemporaryDirectory(prefix="kilons-quick-") as tmp:
        root=Path(tmp);fb=root/"fb";fb.write_bytes(bytes(WIDTH*HEIGHT*4))
        fifo=root/"input";os.mkfifo(fifo,0o600);device=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        port,wl=reserve_port(),reserve_port()
        while port==wl:wl=reserve_port()
        env=dict(os.environ,HOME=tmp,KILONS_TEST_FB=str(fb),KILONS_TEST_INPUT=str(fifo),
                 KILONS_TEST_SOCKET=str(root/"socket"),KILONS_TEST_PORT=str(port),
                 KILONS_TEST_RUNTIME=tmp,KILONS_TEST_WAYLAND_PORT=str(wl),
                 QT_QPA_PLATFORM="kilons",QT_QPA_PLATFORM_PLUGIN_PATH=plugins,
                 QT_SCALE_FACTOR="1",QT_AUTO_SCREEN_SCALE_FACTOR="0",QT_STYLE_OVERRIDE="Fusion")
        procs=[]
        def wait(fn,label):
            for _ in range(400):
                result=fn()
                if result:return result
                if any(p.poll() is not None for p in procs):break
                time.sleep(.03)
            raise AssertionError(label+"\n"+(root/"log").read_text(errors="replace"))
        def event(kind,code,value):
            os.write(device,struct.pack("<QHHi",0,kind,code,value))
        try:
            with (root/"log").open("wb") as log:
                procs.append(subprocess.Popen([desktop_bin],env=env,stdout=log,stderr=log))
                wait(lambda:any(fb.read_bytes()[:1024]),"desktop")
                procs.append(subprocess.Popen([app,"--verify"],env=env,stdout=log,stderr=log))
                pos=wait(lambda:marker_position(fb.read_bytes(),0x13579B),"Qt Quick first frame")
                # Marker is at (24,24) in the client. Click the center of the button.
                x,y=pos[0]+90,pos[1]+120
                assert 0<=x<WIDTH and 0<=y<HEIGHT,(pos,x,y)
                event(2,0,x-WIDTH//2);event(2,1,y-HEIGHT//2)
                event(1,0x110,1);event(1,0x110,0)
                wait(lambda:marker_position(fb.read_bytes(),0x17C964),"Qt Quick click repaint")
                print("Qt Quick software QPA rendering and pointer input PASS")
        finally:
            for p in reversed(procs):
                if p.poll() is None:p.terminate()
                try:p.wait(timeout=4)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            os.close(device)
if __name__=="__main__":main(*sys.argv[1:])
