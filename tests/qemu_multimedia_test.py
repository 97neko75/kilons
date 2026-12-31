#!/usr/bin/env python3
"""Check virtio scanout and AC'97 playback/capture on QEMU devices."""
from guest_markers import find_marker
import argparse
import selectors
import pathlib
import struct
import subprocess
import tempfile
import time
import wave
from qemu_core_test import send_keys


def capture(guest, path, partial=False):
    guest.stdin.write(f"screendump {path}\n".encode())
    guest.stdin.flush()
    with selectors.DefaultSelector() as events:
        events.register(guest.stdout, selectors.EVENT_READ)
        data=bytearray()
        deadline=time.monotonic()+5
        while time.monotonic()<deadline:
            if not events.select(max(0,deadline-time.monotonic())):break
            chunk=guest.stdout.read(4096)
            if not chunk:break
            data.extend(chunk)
            if b"(qemu) " in data:break
        else:raise RuntimeError("monitor timeout")
    if b"Error" in data or not path.exists():raise RuntimeError("screendump failed: "+repr(data))
    ppm=path.read_bytes()
    # QEMU writes a binary PPM with a three-line header.
    header,dimensions,maximum,pixels=ppm.split(b"\n",3)
    if header!=b"P6" or maximum!=b"255" or dimensions!=b"800 600":
        raise RuntimeError(f"unexpected screenshot format {header!r} {dimensions!r} {maximum!r}")
    if pixels[(10*800+10)*3:(10*800+10)*3+3]!=bytes((0x40,0x80,0xc0)):
        raise RuntimeError("virtio GPU did not present the expected pixels")
    if partial:
        if pixels[(25*800+45)*3:(25*800+45)*3+3]!=bytes((0xe0,0x20,0x60)):
            raise RuntimeError("virtio GPU partial update missing")
        if pixels[(25*800+60)*3:(25*800+60)*3+3]!=bytes((0x40,0x80,0xc0)):
            raise RuntimeError("virtio GPU partial update changed adjacent pixels")
        if pixels[(423*800+605)*3:(423*800+605)*3+3]!=bytes((0x20,0xd0,0x40)):
            raise RuntimeError("virtio GPU distant update missing")

def check_audio(path):
    """Inspect the actual QEMU AC97 output after QEMU closes the WAV file."""
    with wave.open(str(path), "rb") as wav:
        if wav.getnchannels()!=2 or wav.getsampwidth()!=2:
            raise RuntimeError("unexpected QEMU audio format")
        rate=wav.getframerate()
        data=wav.readframes(wav.getnframes())
    frames=list(struct.iter_unpack("<hh",data))
    nonzero=[left for left,right in frames if left or right]
    # The desktop may set independent left/right mixer gains. Compare the
    # waveform correlation instead of requiring identical sample values.
    lr=sum(left*right for left,right in frames)
    ll=sum(left*left for left,right in frames)
    rr=sum(right*right for left,right in frames)
    if len(nonzero)<rate//25 or not ll or not rr or lr<=0 or lr*lr<.90*ll*rr:
        raise RuntimeError(f"AC97 stereo output: {len(nonzero)} nonzero frames, invalid channels")
    crossings=sum((a<0)!=(b<0) for a,b in zip(nonzero,nonzero[1:]))
    frequency=crossings*rate/(2*len(nonzero))
    if not 350<frequency<530:
        raise RuntimeError(f"unexpected AC97 tone frequency {frequency:.1f} Hz")


def check_capture(iso, logdir):
    # The WAV backend is output-only. Use QEMU's timer-based silent input
    # for a separate boot so this test does not require a host microphone.
    with tempfile.NamedTemporaryFile(prefix="capture-",suffix=".log",dir=logdir,delete=False) as f:
        log=pathlib.Path(f.name)
    print(f"Guest capture log: {log}",flush=True)
    command=["qemu-system-x86_64","-cdrom",iso,"-m","256M","-no-reboot",
             "-display","none","-audiodev","none,id=audio",
             "-device","AC97,audiodev=audio","-serial",f"file:{log}","-monitor","stdio"]
    with subprocess.Popen(command,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
        def wait(marker,start=0,timeout=60):
            deadline=time.monotonic()+timeout
            while time.monotonic()<deadline:
                data=log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos>=0:return pos
                if guest.poll() is not None or b"mediacheck capture: FAIL" in data:break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r} in {log}\n"+log.read_text(errors="replace"))
        try:
            offset=wait(b"kilons: AC97 PCM output initialized")
            offset=wait(b"pksh$ ",offset)
            send_keys(guest,(*"mediacheck","spc",*"capture","ret"))
            offset=wait(b"mediacheck capture: PASS",offset)
            wait(b"pksh$ ",offset)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:guest.wait(timeout=3)
                except subprocess.TimeoutExpired:guest.kill();guest.wait()
    print("QEMU AC97 PCM capture and simultaneous playback claim PASS",flush=True)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("iso")
    args=parser.parse_args()
    logdir=pathlib.Path(args.iso).resolve().parent/"guest-logs"
    logdir.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix="multimedia-",suffix=".log",dir=logdir,delete=False) as f:
        log=pathlib.Path(f.name)
    print(f"Guest serial log: {log}",flush=True)
    audio_dir=tempfile.TemporaryDirectory(prefix="kilons-audio-")
    audio_path=pathlib.Path(audio_dir.name)/"ac97.wav"
    command=["qemu-system-x86_64","-cdrom",args.iso,"-m","256M","-no-reboot",
             "-display","none","-vga","none","-device","virtio-vga",
             "-audiodev",f"wav,id=audio,path={audio_path}","-device","AC97,audiodev=audio",
             "-serial",f"file:{log}","-monitor","stdio"]
    with subprocess.Popen(command,stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0) as guest:
        def wait(marker,start=0,timeout=60):
            deadline=time.monotonic()+timeout
            while time.monotonic()<deadline:
                data=log.read_bytes()
                pos = find_marker(data, marker, start)
                if pos>=0:return pos
                if guest.poll() is not None or b"mediacheck " in data[start:] and b": FAIL" in data[start:]:break
                time.sleep(.1)
            raise RuntimeError(f"Missing {marker!r} in {log}\n"+log.read_text(errors="replace"))
        try:
            offset=wait(b"kilons: virtio GPU 2D ready")
            offset=wait(b"kilons: AC97 PCM output initialized",offset)
            offset=wait(b"pksh$ ",offset)
            send_keys(guest,(*"mediacheck","spc",*"gpu","ret"))
            offset=wait(b"mediacheck gpu: frame submitted",offset)
            time.sleep(.3)
            with tempfile.TemporaryDirectory(prefix="kilons-screen-") as directory:
                capture(guest,pathlib.Path(directory)/"screen.ppm")
                offset=wait(b"mediacheck gpu: partial frame submitted",offset)
                time.sleep(.3)
                capture(guest,pathlib.Path(directory)/"partial.ppm",partial=True)
            offset=wait(b"mediacheck gpu: PASS",offset)
            offset=wait(b"pksh$ ",offset)
            send_keys(guest,(*"mediacheck","spc",*"audio","ret"))
            offset=wait(b"mediacheck audio: PASS",offset)
            offset=wait(b"pksh$ ",offset)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:guest.wait(timeout=3)
                except subprocess.TimeoutExpired:guest.kill();guest.wait()
    try:
        check_audio(audio_path)
        print("QEMU virtio GPU partial updates, OSS mixer and AC97 PCM output PASS",flush=True)
        check_capture(args.iso,logdir)
    finally:
        audio_dir.cleanup()


if __name__=="__main__":
    main()
