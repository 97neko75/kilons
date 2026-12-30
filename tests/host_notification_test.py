"""Exercise the native notification service with real D-Bus messages."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0,str(Path(__file__).parent))
from host_session_bus_test import Client, message, string, align

def main(bus_bin,service_bin,desktop_bin,send_bin):
    with tempfile.TemporaryDirectory(prefix="kilons-notify-") as temp:
        with socket.socket() as s:
            s.bind(("127.0.0.1",0));port=s.getsockname()[1]
        with socket.socket() as s:
            s.bind(("127.0.0.1",0));display_port=s.getsockname()[1]
        with socket.socket() as s:
            s.bind(("127.0.0.1",0));wayland_port=s.getsockname()[1]
        fb=Path(temp)/"fb";fb.write_bytes(bytes(640*480*4))
        fifo=Path(temp)/"input";os.mkfifo(fifo,0o600)
        device=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        env=dict(os.environ,KILONS_DBUS_TEST_PORT=str(port),KILONS_TEST_PORT=str(display_port),
                 KILONS_TEST_WAYLAND_PORT=str(wayland_port),KILONS_TEST_RUNTIME=temp,
                 KILONS_TEST_SOCKET=str(Path(temp)/"socket"),KILONS_TEST_FB=str(fb),
                 KILONS_TEST_INPUT=str(fifo),HOME=temp)
        log=Path(temp)/"log"
        with log.open("wb") as output:
            bus=subprocess.Popen([bus_bin,str(port)],stdout=output,stderr=output)
            service=None;client=None;desktop=None
            try:
                for _ in range(100):
                    try:client=Client(port);break
                    except ConnectionRefusedError:time.sleep(.02)
                assert client
                desktop=subprocess.Popen([desktop_bin],env=env,stdout=output,stderr=output)
                for _ in range(100):
                    if any(fb.read_bytes()[:1024]):break
                    time.sleep(.02)
                service=subprocess.Popen([service_bin],env=env,stdout=output,stderr=output)
                for _ in range(100):
                    result=client.call("NameHasOwner","s",("org.freedesktop.Notifications",))
                    if struct.unpack_from("<I",result[3])[0]:break
                    time.sleep(.02)
                else:raise AssertionError(log.read_text())
                def call(member,sig="",args=()):
                    seq=client.send(1,[(1,"o","/org/freedesktop/Notifications"),
                        (2,"s","org.freedesktop.Notifications"),(3,"s",member),
                        (6,"s","org.freedesktop.Notifications")],sig,args)
                    return client.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)
                sent=subprocess.run([send_bin,"--timeout","5000","CLI title","CLI body"],
                    env=env,capture_output=True,text=True,timeout=5)
                assert sent.returncode==0 and int(sent.stdout.strip())>0,(sent,log.read_text())
                assert call("GetCapabilities")[0]==2
                info=call("GetServerInformation");assert info[2][8]=="ssss"
                # The shared test encoder only handles basic values. Build the
                # full Notify body using D-Bus array alignment explicitly.
                body=bytearray()
                def u(n):
                    body.extend(bytes((-len(body))%4));body.extend(struct.pack("<I",n&0xffffffff))
                def st(s):
                    v=s.encode();u(len(v));body.extend(v+b"\0")
                st("Test");u(0);st("");st("Summary");st("Body")
                u(0);u(0);body.extend(bytes((-len(body))%8));u(5000)
                # Replace the empty body of a normal message with the encoded body.
                fields=[(1,"o","/org/freedesktop/Notifications"),(2,"s","org.freedesktop.Notifications"),
                        (3,"s","Notify"),(6,"s","org.freedesktop.Notifications")]
                seq=client.seq;client.seq+=1
                packet=message(1,seq,fields,"susssasa{sv}i",())
                struct.pack_into("<I",packet,4,len(body));packet.extend(body)
                client.s.sendall(packet)
                note=client.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)
                assert note[0]==2,(note,log.read_text())
                id,=struct.unpack_from("<I",note[3]);assert id
                seq=client.send(1,[(1,"o","/org/freedesktop/Notifications"),
                    (2,"s","org.freedesktop.Notifications"),(3,"s","CloseNotification"),
                    (6,"s","org.freedesktop.Notifications")],"u",(id,))
                assert client.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)[0]==2
                print("Native notification D-Bus registration, Notify and CloseNotification PASS")
            finally:
                if client:client.close()
                os.close(device)
                for p in (service,desktop,bus):
                    if p and p.poll() is None:p.terminate()
                    if p:
                        try:p.wait(timeout=3)
                        except subprocess.TimeoutExpired:p.kill();p.wait()
if __name__=="__main__":main(*sys.argv[1:])
