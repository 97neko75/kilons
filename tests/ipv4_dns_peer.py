"""An isolated Ethernet DNS server for QEMU's socket netdev."""
import ipaddress
import select
import socket
import struct
import threading

MAC = bytes.fromhex("525400aabbcc")
IP = ipaddress.IPv4Address("192.0.2.1").packed
ANSWER = ipaddress.IPv4Address("203.0.113.7").packed


def checksum(data):
    if len(data) & 1:
        data += b"\0"
    total = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return (~total) & 65535


class DNSPeer:
    def __init__(self):
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.listener.settimeout(30)
        self.port = self.listener.getsockname()[1]
        self.conn = None
        self.stop = threading.Event()
        self.error = None
        self.queries = 0
        self.thread = threading.Thread(target=self.run, daemon=True)

    def start(self):
        self.thread.start()
        return self

    def close(self):
        self.stop.set()
        if self.conn:
            try:
                self.conn.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.listener.close()
        self.thread.join(timeout=3)

    def send(self, frame):
        self.conn.sendall(struct.pack("!I", len(frame)) + frame)

    def handle(self, frame):
        if len(frame) < 42:
            return
        src_mac = frame[6:12]
        kind = frame[12:14]
        if kind == b"\x08\x06":
            arp = frame[14:42]
            if arp[:8] != b"\x00\x01\x08\x00\x06\x04\x00\x01" or arp[24:28] != IP:
                return
            response = b"\x00\x01\x08\x00\x06\x04\x00\x02" + MAC + IP + arp[8:18]
            self.send(src_mac + MAC + kind + response)
            return
        if kind != b"\x08\x00":
            return
        ip = frame[14:]
        ihl = (ip[0] & 15) * 4
        size = struct.unpack_from("!H", ip, 2)[0]
        if ip[0] >> 4 != 4 or ihl < 20 or size > len(ip) or ip[9] != 17 or ip[16:20] != IP:
            return
        udp = ip[ihl:size]
        if len(udp) < 20:
            return
        sport, dport, length, _ = struct.unpack_from("!HHHH", udp)
        if dport != 53 or length != len(udp):
            return
        query = udp[8:]
        pos = 12
        while pos < len(query) and query[pos]:
            label = query[pos]
            if label > 63 or pos + label + 1 >= len(query):
                return
            pos += label + 1
        if pos + 5 > len(query) or query[pos+1:pos+5] != b"\x00\x01\x00\x01":
            return
        question = query[12:pos+5]
        reply = (query[:2] + struct.pack("!HHHHH", 0x8180, 1, 1, 0, 0) +
                 question + b"\xc0\x0c\x00\x01\x00\x01" +
                 struct.pack("!IH", 60, 4) + ANSWER)
        self.queries += 1
        dst = ip[12:16]
        udp_reply = struct.pack("!HHHH", 53, sport, len(reply) + 8, 0) + reply
        pseudo = IP + dst + struct.pack("!BBH", 0, 17, len(udp_reply))
        value = checksum(pseudo + udp_reply) or 65535
        udp_reply = udp_reply[:6] + struct.pack("!H", value) + udp_reply[8:]
        header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(udp_reply), 1, 0,
                             64, 17, 0, IP, dst)
        header = header[:10] + struct.pack("!H", checksum(header)) + header[12:]
        self.send(src_mac + MAC + kind + header + udp_reply)

    def run(self):
        try:
            self.conn, _ = self.listener.accept()
            pending = bytearray()
            while not self.stop.is_set():
                if not select.select([self.conn], [], [], 0.1)[0]:
                    continue
                data = self.conn.recv(65536)
                if not data:
                    break
                pending.extend(data)
                while len(pending) >= 4:
                    size = struct.unpack_from("!I", pending)[0]
                    if size > 65536:
                        raise ValueError("invalid Ethernet frame length")
                    if len(pending) < size + 4:
                        break
                    frame = bytes(pending[4:4+size])
                    del pending[:4+size]
                    self.handle(frame)
        except (OSError, ValueError) as exc:
            if not self.stop.is_set():
                self.error = repr(exc)
