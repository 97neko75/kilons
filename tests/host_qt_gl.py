"""Run a Qt OpenGL window through the kilons QPA and real host virglrenderer."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
from host_qt_widgets import reserve_port


def main():
    desktop, demo, plugins = (Path(p).resolve() for p in sys.argv[1:4])
    with tempfile.TemporaryDirectory(prefix="kilons-qt-gl-") as tmp:
        root=Path(tmp)
        fb,fifo,log=(root / n for n in ("fb","input","log"))
        with fb.open("wb") as f:
            f.truncate(640*480*4)
        os.mkfifo(fifo,0o600)
        device=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        port,wl=reserve_port(),reserve_port()
        while wl==port:wl=reserve_port()
        env=dict(os.environ,KILONS_TEST_FB=str(fb),KILONS_TEST_INPUT=str(fifo),
                 KILONS_TEST_SOCKET=str(root/"socket"),KILONS_TEST_PORT=str(port),
                 KILONS_TEST_RUNTIME=str(root),KILONS_TEST_WAYLAND_PORT=str(wl),
                 QT_QPA_PLATFORM="kilons",QT_QPA_PLATFORM_PLUGIN_PATH=str(plugins),
                 LIBGL_ALWAYS_SOFTWARE="1",EGL_PLATFORM="surfaceless",
                 QT_SCALE_FACTOR="1",QT_STYLE_OVERRIDE="Fusion")
        processes=[]
        try:
            with log.open("wb") as output:
                processes.append(subprocess.Popen([desktop],env=env,stdout=output,stderr=subprocess.STDOUT))
                deadline=time.monotonic()+30
                while not any(fb.read_bytes()[:1024]) and time.monotonic()<deadline:
                    if processes[0].poll() is not None:break
                    time.sleep(.05)
                processes.append(subprocess.Popen([demo],env=env,stdout=output,stderr=subprocess.STDOUT))
                # The clear color and the interpolated triangle must both reach
                # the desktop framebuffer. Window decorations alone cannot pass.
                while time.monotonic()<deadline:
                    data=fb.read_bytes()
                    counts=[0,0,0]
                    for (p,) in struct.iter_unpack("<I",data):
                        rgb=((p>>16)&255,(p>>8)&255,p&255)
                        top=max(range(3),key=rgb.__getitem__)
                        if rgb[top]>130 and rgb[top]-max(rgb[(top+1)%3],rgb[(top+2)%3])>50:
                            counts[top]+=1
                    if b"KILONS_QT_3D_READY" in log.read_bytes() and min(counts)>100:
                        print("Qt QPA OpenGL virgl window pixel test PASS",flush=True)
                        return
                    if any(p.poll() is not None for p in processes):break
                    time.sleep(.1)
                raise AssertionError("Qt 3D output missing\n"+log.read_text(errors="replace"))
        finally:
            for p in reversed(processes):
                if p.poll() is None:p.terminate()
                try:p.wait(timeout=3)
                except subprocess.TimeoutExpired:p.kill();p.wait()
            os.close(device)


if __name__=="__main__":
    main()
