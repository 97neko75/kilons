#!/usr/bin/env python3
"""Exercise the installed sound control through the actual desktop and AC97."""
from guest_markers import find_marker
import pathlib
import subprocess
import sys
import tempfile
import time
from qemu_core_test import send_keys
from qemu_multimedia_test import check_audio


def main():
    iso=pathlib.Path(sys.argv[1]).resolve()
    logs=iso.parent/"guest-logs"
    logs.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="desktop-sound-",suffix=".log",dir=logs,delete=False) as f:
        log=pathlib.Path(f.name)
    print(f"Desktop sound serial log: {log}",flush=True)
    with tempfile.TemporaryDirectory(prefix="kilons-desktop-audio-") as tmp:
        audio=pathlib.Path(tmp)/"audio.wav"
        args=["qemu-system-x86_64","-cdrom",str(iso),"-m","512M","-no-reboot",
              "-display","none","-vga","none","-device","virtio-vga",
              "-audiodev",f"wav,id=audio,path={audio}","-device","AC97,audiodev=audio",
              "-serial",f"file:{log}","-monitor","stdio"]
        with subprocess.Popen(args,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
            def wait(marker,start=0,timeout=90):
                deadline=time.monotonic()+timeout
                while time.monotonic()<deadline:
                    data=log.read_bytes()
                    pos = find_marker(data, marker, start)
                    if pos>=0:return pos
                    if guest.poll() is not None or b"kdesktop: setup failed" in data:break
                    time.sleep(.1)
                raise RuntimeError(f"Missing {marker!r}:\n"+log.read_text(errors="replace"))
            try:
                wait(b"Advanced options for kilons")
                send_keys(guest,("down","ret","down","down","ret"))
                wait(b"kilons: AC97 PCM output initialized")
                offset=wait(b"kdesktop: first client tile presented")
                send_keys(guest,("meta_l", "down", "down", "down", "ret"))
                offset=wait(b"kgmixer: ready",offset)
                offset=wait(b"kdesktop: window created Sound",offset)
                send_keys(guest,("down","down","right"))
                offset=wait(b"kgmixer: record gain 80,75",offset)
                send_keys(guest,("s",))
                offset=wait(b"kgmixer: input line",offset)
                send_keys(guest,("s",))
                offset=wait(b"kgmixer: input mic",offset)
                send_keys(guest,("up","up"))
                send_keys(guest,("right","m"))
                time.sleep(.2)
                send_keys(guest,("m",))
                time.sleep(.2)
                send_keys(guest,("t",))
                offset=wait(b"kgmixer: Test tone completed",offset)
                time.sleep(.5)
                send_keys(guest,("ctrl-alt-esc",))
                wait(b"pksh$ ",offset)
            finally:
                if guest.poll() is None:
                    guest.terminate()
                    try:guest.wait(timeout=3)
                    except subprocess.TimeoutExpired:guest.kill();guest.wait()
        check_audio(audio)
    print("QEMU desktop playback, recording controls and PCM tone PASS",flush=True)


if __name__=="__main__":
    main()
