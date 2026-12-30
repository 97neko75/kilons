"""Exercise the StatusNotifierWatcher service over the real session bus."""
from pathlib import Path
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0,str(Path(__file__).parent))
from host_session_bus_test import Client, body_string

def main(bus_bin, watcher_bin):
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1",0))
        port=reserve.getsockname()[1]
    env=dict(os.environ,KILONS_DBUS_TEST_PORT=str(port))
    with tempfile.TemporaryFile() as log:
        bus=subprocess.Popen([bus_bin,str(port)],stdout=log,stderr=log)
        watcher=None
        clients=[]
        try:
            for _ in range(100):
                try:
                    observer=Client(port);clients.append(observer);break
                except ConnectionRefusedError:time.sleep(.02)
            else:raise AssertionError("bus startup failed")
            watcher=subprocess.Popen([watcher_bin],env=env,stdout=log,stderr=log)
            for _ in range(100):
                result=observer.call("NameHasOwner","s",("org.kde.StatusNotifierWatcher",))
                if struct.unpack_from("<I",result[3])[0]:break
                if watcher.poll() is not None:raise AssertionError("watcher exited")
                time.sleep(.02)
            else:raise AssertionError("watcher not registered")
            item=Client(port);clients.append(item)
            def call(client,iface,member,sig="",args=()):
                seq=client.send(1,[(1,"o","/StatusNotifierWatcher"),(2,"s",iface),
                    (3,"s",member),(6,"s","org.kde.StatusNotifierWatcher")],sig,args)
                return client.receive(lambda m:m[0] in (2,3) and m[2].get(5)==seq)
            iface="org.kde.StatusNotifierWatcher"
            props="org.freedesktop.DBus.Properties"
            assert call(item,iface,"RegisterStatusNotifierItem","s",("/StatusNotifierItem",))[0]==2
            assert call(item,iface,"RegisterStatusNotifierItem","s",("/StatusNotifierItem",))[0]==2
            registered=call(observer,props,"Get","ss",(iface,"RegisteredStatusNotifierItems"))
            assert registered[0]==2 and registered[2][8]=="v" and item.name.encode() in registered[3],registered
            assert call(item,iface,"RegisterStatusNotifierItem","s",(observer.name,))[0]==3
            assert call(observer,iface,"RegisterStatusNotifierHost","s",(observer.name,))[0]==2
            hosts=call(observer,props,"Get","ss",(iface,"IsStatusNotifierHostRegistered"))
            assert hosts[0]==2 and struct.unpack_from("<I",hosts[3],4)[0]==1,hosts
            allprops=call(observer,props,"GetAll","s",(iface,))
            assert allprops[0]==2 and allprops[2][8]=="a{sv}" and b"ProtocolVersion" in allprops[3]
            item.close();clients.remove(item)
            for _ in range(100):
                registered=call(observer,props,"Get","ss",(iface,"RegisteredStatusNotifierItems"))
                if item.name.encode() not in registered[3]:break
                time.sleep(.02)
            else:raise AssertionError("disconnected item retained")
            print("StatusNotifierWatcher registration, permissions, properties and disconnect PASS")
        finally:
            for c in clients:c.close()
            for p in (watcher,bus):
                if p and p.poll() is None:p.terminate()
                if p:
                    try:p.wait(timeout=3)
                    except subprocess.TimeoutExpired:p.kill();p.wait()
            if sys.exc_info()[0]:
                log.seek(0);print(log.read().decode(errors="replace"),file=sys.stderr)
if __name__=="__main__":main(*sys.argv[1:])
