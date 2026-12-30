"""Deterministic Ethernet peer for QEMU's socket netdev (no TAP or root)."""
import ipaddress
import select
import socket
import struct
import threading
import time

MAC = bytes.fromhex("525400aabbcc")
ROUTER = ipaddress.IPv6Address("fe80::1").packed
GLOBAL = ipaddress.IPv6Address("fd42:6b69:6c6f::2").packed
PREFIX = ipaddress.IPv6Address("fd42:6b69:6c6f::").packed
NODES = ipaddress.IPv6Address("ff02::1").packed
UNSPEC = bytes(16)


def checksum(data):
    if len(data) & 1:
        data += b"\0"
    value = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while value >> 16:
        value = (value & 65535) + (value >> 16)
    return (~value) & 65535


def transport(src, dst, proto, data):
    return checksum(src + dst + struct.pack("!I3xB", len(data), proto) + data)


def checksummed(src, dst, proto, data, offset):
    data = bytearray(data)
    struct.pack_into("!H", data, offset, 0)
    value = transport(src, dst, proto, bytes(data))
    struct.pack_into("!H", data, offset, value or 65535)
    return bytes(data)


class IPv6Peer:
    def __init__(self, drop_first=False):
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.listener.settimeout(30)
        self.port = self.listener.getsockname()[1]
        self.conn = None
        self.stopping = threading.Event()
        self.error = None
        self.drop_first = drop_first
        self.dropped = 0
        self.tcp = {}
        self.thread = threading.Thread(target=self.run, daemon=True)

    def start(self):
        self.thread.start()
        return self

    def close(self):
        self.stopping.set()
        if self.conn:
            try:
                self.conn.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.listener.close()
        self.thread.join(timeout=3)

    def send(self, dst_mac, src, dst, proto, payload, hop=64):
        packet = struct.pack("!IHBB", 6 << 28, len(payload), proto, hop) + src + dst + payload
        frame = dst_mac + MAC + b"\x86\xdd" + packet
        self.conn.sendall(struct.pack("!I", len(frame)) + frame)

    def advertise(self):
        # Router advertisement, source link-layer option, autonomous /64 prefix.
        ra = bytearray(struct.pack("!BBHBBHII", 134, 0, 0, 64, 0, 1800, 0, 0))
        ra += b"\x01\x01" + MAC
        ra += struct.pack("!BBBBIII", 3, 4, 64, 0xc0, 3600, 1800, 0) + PREFIX
        self.send(bytes.fromhex("333300000001"), ROUTER, NODES, 58,
                  checksummed(ROUTER, NODES, 58, ra, 2), 255)

    def handle(self, frame):
        if len(frame) < 54 or frame[12:14] != b"\x86\xdd":
            return
        ip = frame[14:]
        length = struct.unpack_from("!H", ip, 4)[0]
        if ip[0] >> 4 != 6 or len(ip) < 40 + length:
            return
        src, dst, proto = ip[8:24], ip[24:40], ip[6]
        body = ip[40:40 + length]
        if transport(src, dst, proto, body):
            return
        guest_mac = frame[6:12]
        if proto == 58 and len(body) >= 8:
            if body[0] == 133:
                self.advertise()
            elif body[0] == 135 and len(body) >= 24:
                target = body[8:24]
                if target not in (ROUTER, GLOBAL) or src == UNSPEC:
                    return
                na = b"\x88\x00\x00\x00\x60\x00\x00\x00" + target + b"\x02\x01" + MAC
                self.send(guest_mac, target, src, 58, checksummed(target, src, 58, na, 2), 255)
            elif body[0] == 128 and dst in (ROUTER, GLOBAL):
                reply = bytearray(body)
                reply[0] = 129
                self.send(guest_mac, dst, src, 58, checksummed(dst, src, 58, reply, 2))
        elif proto == 17 and dst == GLOBAL and len(body) >= 8:
            sport, dport, size, _ = struct.unpack_from("!HHHH", body)
            if dport != 7777 or size != len(body):
                return
            reply = struct.pack("!HHHH", dport, sport, size, 0) + body[8:]
            self.send(guest_mac, dst, src, 17, checksummed(dst, src, 17, reply, 6))
        elif proto == 6 and dst == GLOBAL and len(body) >= 20:
            sport, dport, seq, ack = struct.unpack_from("!HHII", body)
            if dport != 7777:
                return
            offset, flags = (body[12] >> 4) * 4, body[13]
            if offset < 20 or offset > len(body):
                return
            key = (src, sport)
            def reply(s, a, f, data=b"", options=b""):
                h = struct.pack("!HHIIBBHHH", dport, sport, s & 0xffffffff,
                                a & 0xffffffff, (5 + len(options)//4) << 4, f,
                                8192, 0, 0) + options + data
                self.send(guest_mac, dst, src, 6, checksummed(dst, src, 6, h, 16))
            if flags & 2:
                self.tcp.setdefault(key, {"seq": 0x31415927, "next": (seq + 1) & 0xffffffff})
                state = self.tcp[key]
                reply(state["seq"] - 1, state["next"], 0x12, options=b"\x02\x04\x05\xa0")
                return
            state = self.tcp.get(key)
            if not state:
                return
            data = body[offset:]
            if data:
                if self.drop_first and not self.dropped:
                    self.dropped += 1
                    return
                if seq == state["next"]:
                    state["next"] = (seq + len(data)) & 0xffffffff
                    reply(state["seq"], state["next"], 0x18, data)
                    state["seq"] = (state["seq"] + len(data)) & 0xffffffff
                else:
                    reply(state["seq"], state["next"], 0x10)
            if flags & 1:
                if seq == state["next"]:
                    state["next"] = (state["next"] + 1) & 0xffffffff
                reply(state["seq"], state["next"], 0x11)

    def run(self):
        try:
            self.conn, _ = self.listener.accept()
            self.conn.setblocking(False)
            pending = bytearray()
            next_ra = time.monotonic() + 1
            while not self.stopping.is_set():
                now = time.monotonic()
                if now >= next_ra:
                    self.advertise()
                    next_ra = now + 2
                if select.select([self.conn], [], [], 0.1)[0]:
                    chunk = self.conn.recv(65536)
                    if not chunk:
                        break
                    pending.extend(chunk)
                    while len(pending) >= 4:
                        size = struct.unpack_from("!I", pending)[0]
                        if size > 65536:
                            raise ValueError("invalid QEMU frame length")
                        if len(pending) < size + 4:
                            break
                        frame = bytes(pending[4:4 + size])
                        del pending[:4 + size]
                        self.handle(frame)
        except (OSError, ValueError) as exc:
            if not self.stopping.is_set():
                self.error = repr(exc)
