#!/usr/bin/env python3
"""Exercise the kilons bus over a loopback-only test transport."""
import os
import socket
import struct
import subprocess
import sys
import time


def align(n, a):
    return (n + a - 1) & -a


def pad(b, a):
    b.extend(bytes(align(len(b), a) - len(b)))


def string(b, s, sig=False):
    data = s.encode()
    if sig:
        b.append(len(data))
    else:
        pad(b, 4)
        b.extend(struct.pack('<I', len(data)))
    b.extend(data + b'\0')


def message(kind, serial, fields, signature='', args=()):
    b = bytearray(struct.pack('<BBBBIII', ord('l'), kind, 0, 1, 0, serial, 0))
    for code, typ, value in fields + ([(8, 'g', signature)] if signature else []):
        pad(b, 8)
        b.extend(bytes((code, 1, ord(typ), 0)))
        if typ == 'u':
            pad(b, 4)
            b.extend(struct.pack('<I', value))
        else:
            string(b, value, typ == 'g')
    struct.pack_into('<I', b, 12, len(b) - 16)
    pad(b, 8)
    start = len(b)
    for typ, value in zip(signature, args):
        if typ in 'so':
            string(b, value)
        elif typ == 'u':
            pad(b, 4)
            b.extend(struct.pack('<I', value))
        else:
            raise AssertionError(typ)
    struct.pack_into('<I', b, 4, len(b) - start)
    return b


def exact(s, n):
    b = bytearray()
    while len(b) < n:
        part = s.recv(n - len(b))
        if not part:
            raise EOFError('bus closed')
        b.extend(part)
    return b


def read_message(s):
    b = exact(s, 16)
    endian = '<' if b[0] == ord('l') else '>'
    body, serial, hlen = struct.unpack_from(endian + 'III', b, 4)
    assert hlen < 4096 and body < 65536
    b.extend(exact(s, align(16 + hlen, 8) - 16 + body))
    fields = {}
    pos, end = 16, 16 + hlen
    while pos < end:
        pos = align(pos, 8)
        code, length, typ, zero = b[pos:pos + 4]
        assert length == 1 and zero == 0
        pos += 4
        if chr(typ) == 'u':
            pos = align(pos, 4)
            value, = struct.unpack_from(endian + 'I', b, pos)
            pos += 4
        else:
            if chr(typ) == 'g':
                n = b[pos]
                pos += 1
            else:
                pos = align(pos, 4)
                n, = struct.unpack_from(endian + 'I', b, pos)
                pos += 4
            value = bytes(b[pos:pos+n]).decode()
            pos += n + 1
        fields[code] = value
    return b[1], serial, fields, bytes(b[align(end, 8):])


def body_string(b):
    n, = struct.unpack_from('<I', b)
    return b[4:4+n].decode()


class Client:
    def __init__(self, port):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=4)
        self.seq = 1
        uid = str(os.getuid()).encode().hex().encode()
        self.s.sendall(b'\0AUTH EXTERNAL ' + uid + b'\r\n')
        line = bytearray()
        while not line.endswith(b'\r\n'):
            line.extend(exact(self.s, 1))
        assert line.startswith(b'OK '), line
        self.s.sendall(b'BEGIN\r\n')
        kind, _, _, body = self.call('Hello')
        assert kind == 2
        self.name = body_string(body)

    def send(self, kind, fields, sig='', args=()):
        seq = self.seq
        self.seq += 1
        self.s.sendall(message(kind, seq, fields, sig, args))
        return seq

    def call(self, member, sig='', args=()):
        seq = self.send(1, [(1, 'o', '/org/freedesktop/DBus'),
                            (2, 's', 'org.freedesktop.DBus'),
                            (3, 's', member), (6, 's', 'org.freedesktop.DBus')], sig, args)
        return self.receive(lambda m: m[0] in (2, 3) and m[2].get(5) == seq)

    def receive(self, predicate):
        for _ in range(100):
            m = read_message(self.s)
            if predicate(m):
                return m
        raise AssertionError('expected message not found')

    def close(self):
        self.s.close()


def main(binary):
    with socket.socket() as reserve:
        reserve.bind(('127.0.0.1', 0))
        port = reserve.getsockname()[1]
    server = subprocess.Popen([binary, str(port)])
    clients = []
    try:
        for _ in range(100):
            try:
                a = Client(port)
                clients.append(a)
                break
            except ConnectionRefusedError:
                time.sleep(.02)
        else:
            raise AssertionError('bus did not start')
        b = Client(port)
        clients.append(b)
        assert a.name != b.name
        assert a.call('GetId')[0] == 2
        assert a.call('ListNames')[0] == 2
        def standard_call(interface, member):
            seq = a.send(1, [(1, 'o', '/org/freedesktop/DBus'),
                             (2, 's', interface), (3, 's', member),
                             (6, 's', 'org.freedesktop.DBus')])
            return a.receive(lambda m: m[0] in (2, 3) and m[2].get(5) == seq)
        assert standard_call('org.freedesktop.DBus.Peer', 'Ping')[0] == 2
        xml = standard_call('org.freedesktop.DBus.Introspectable', 'Introspect')
        assert xml[0] == 2 and '<method name="RequestName">' in body_string(xml[3])
        def uint(result):
            assert result[0] == 2, result
            return struct.unpack_from('<I', result[3])[0]
        assert uint(a.call('RequestName', 'su', ('org.kilons.Test', 0))) == 1
        assert uint(b.call('RequestName', 'su', ('org.kilons.Test', 0))) == 2
        queued = a.call('ListQueuedOwners', 's', ('org.kilons.Test',))
        assert queued[0] == 2 and a.name.encode() in queued[3] and b.name.encode() in queued[3]
        assert a.call('ListActivatableNames')[0] == 2
        credentials = b.call('GetConnectionCredentials', 's', (a.name,))
        assert credentials[0] == 2 and credentials[2][8] == 'a{sv}'
        data = credentials[3]
        length, = struct.unpack_from('<I', data)
        assert length == len(data)-8
        pos = 8
        values = {}
        while pos < len(data):
            pos = align(pos, 8)
            n, = struct.unpack_from('<I', data, pos)
            key = data[pos+4:pos+4+n].decode()
            pos += 5+n
            assert data[pos:pos+3] == b'\x01u\x00'
            pos = align(pos+3, 4)
            values[key], = struct.unpack_from('<I', data, pos)
            pos += 4
        assert values == {'UnixUserID': os.getuid(), 'ProcessID': server.pid}
        assert body_string(b.call('GetNameOwner', 's', ('org.kilons.Test',))[3]) == a.name
        assert uint(b.call('GetConnectionUnixUser', 's', (a.name,))) == os.getuid()
        assert b.call('GetNameOwner', 's', ('org.kilons.Missing',))[0] == 3
        assert b.call('AddMatch', 's', ("type='signal',interface='org.kilons.Test'",))[0] == 2
        a.send(4, [(1, 'o', '/test'), (2, 's', 'org.kilons.Test'),
                   (3, 's', 'Changed')], 's', ('hello',))
        m = b.receive(lambda m: m[0] == 4 and m[2].get(3) == 'Changed')
        assert m[2][7] == a.name and body_string(m[3]) == 'hello'
        # Exercise growth of both the incoming and outgoing queues. Fragment
        # the wire message so it crosses several allocation boundaries.
        payload = 'kilons-' * 4096
        wire = message(4, a.seq, [(1, 'o', '/test'), (2, 's', 'org.kilons.Test'),
                                 (3, 's', 'Large')], 's', (payload,))
        a.seq += 1
        for offset in range(0, len(wire), 701):
            a.s.sendall(wire[offset:offset+701])
        m = b.receive(lambda m: m[0] == 4 and m[2].get(3) == 'Large')
        assert m[2][7] == a.name and body_string(m[3]) == payload
        seq = b.send(1, [(1, 'o', '/test'), (2, 's', 'org.kilons.Test'),
                         (3, 's', 'Ping'), (6, 's', 'org.kilons.Test')], 's', ('ping',))
        m = a.receive(lambda m: m[0] == 1 and m[2].get(3) == 'Ping')
        assert m[2][7] == b.name and body_string(m[3]) == 'ping'
        a.send(2, [(5, 'u', seq), (6, 's', b.name)], 's', ('pong',))
        assert body_string(b.receive(lambda m: m[0] == 2 and m[2].get(5) == seq)[3]) == 'pong'
        assert uint(a.call('ReleaseName', 's', ('org.kilons.Test',))) == 1
        assert body_string(a.call('GetNameOwner', 's', ('org.kilons.Test',))[3]) == b.name
        assert b.call('RemoveMatch', 's', ("type='signal',interface='org.kilons.Test'",))[0] == 2
        # A desktop session must support more than the old 16 connections.
        extra = []
        try:
            for _ in range(80):
                extra.append(Client(port))
            assert len({c.name for c in [a, b, *extra]}) == 82
            assert extra[-1].call('GetId')[0] == 2
        finally:
            for client in extra:
                client.close()
        if subprocess.call(['sh', '-c', 'command -v dbus-send >/dev/null']) == 0:
            env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=f'tcp:host=127.0.0.1,port={port}')
            # dbus-send's TCP transport must be explicitly allowed by its client.
            result = subprocess.run(['dbus-send', '--session', '--print-reply',
                '--dest=org.freedesktop.DBus', '/org/freedesktop/DBus',
                'org.freedesktop.DBus.ListNames'], env=env, capture_output=True, timeout=5)
            assert result.returncode == 0, result.stderr
        print('D-Bus authentication, names, queue, routing, signals and external client PASS')
    finally:
        for client in clients:
            client.close()
        server.terminate()
        server.wait(timeout=5)


if __name__ == '__main__':
    main(sys.argv[1])
