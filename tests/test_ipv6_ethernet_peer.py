"""Check the guest-test peer's wire format and loss injection without QEMU."""
import ipaddress
import struct
import unittest

from ipv6_ethernet_peer import IPv6Peer, MAC, GLOBAL, ROUTER, NODES, checksummed, transport


class Wire:
    def __init__(self):
        self.frames = []

    def sendall(self, data):
        size = struct.unpack_from("!I", data)[0]
        if len(data) != size + 4:
            raise AssertionError("bad socket frame length")
        self.frames.append(data[4:])


class PeerTest(unittest.TestCase):
    def setUp(self):
        self.peer = IPv6Peer.__new__(IPv6Peer)
        self.peer.conn = Wire()
        self.peer.drop_first = True
        self.peer.dropped = 0
        self.peer.tcp = {}
        self.mac = bytes.fromhex("525400123456")
        self.addr = ipaddress.IPv6Address("fd42:6b69:6c6f::1234").packed

    def packet(self, src, dst, proto, body, hop=64, dst_mac=MAC):
        ip = struct.pack("!IHBB", 6 << 28, len(body), proto, hop) + src + dst
        return dst_mac + self.mac + b"\x86\xdd" + ip + body

    def response(self, proto):
        frame = self.peer.conn.frames.pop(0)
        ip = frame[14:]
        self.assertEqual(frame[6:12], MAC)
        self.assertEqual(ip[6], proto)
        length = struct.unpack_from("!H", ip, 4)[0]
        body = ip[40:40 + length]
        self.assertEqual(transport(ip[8:24], ip[24:40], proto, body), 0)
        return ip, body

    def tcp(self, seq, ack, flags, data=b""):
        body = struct.pack("!HHIIBBHHH", 49152, 7777, seq, ack, 0x50, flags, 8192, 0, 0) + data
        body = checksummed(self.addr, GLOBAL, 6, body, 16)
        self.peer.handle(self.packet(self.addr, GLOBAL, 6, body))

    def test_router_and_neighbor(self):
        self.peer.advertise()
        ip, ra = self.response(58)
        self.assertEqual((ip[7], ip[8:24], ip[24:40], ra[0]), (255, ROUTER, NODES, 134))
        self.assertEqual((ra[24], ra[25], ra[26]), (3, 4, 64))
        ns = b"\x87\0\0\0" + bytes(4) + GLOBAL + b"\x01\x01" + self.mac
        ns = checksummed(self.addr, GLOBAL, 58, ns, 2)
        self.peer.handle(self.packet(self.addr, GLOBAL, 58, ns, 255))
        ip, na = self.response(58)
        self.assertEqual((ip[7], ip[8:24], ip[24:40], na[0]), (255, GLOBAL, self.addr, 136))

    def test_tcp_drop_and_retry(self):
        self.tcp(100, 0, 2)
        _, synack = self.response(6)
        server_seq, ack = struct.unpack_from("!II", synack, 4)
        self.assertEqual((synack[13], ack), (0x12, 101))
        self.tcp(101, server_seq + 1, 0x10)
        self.tcp(101, server_seq + 1, 0x18, b"hello")
        self.assertEqual((self.peer.dropped, len(self.peer.conn.frames)), (1, 0))
        self.tcp(101, server_seq + 1, 0x18, b"hello")
        _, echo = self.response(6)
        seq, ack = struct.unpack_from("!II", echo, 4)
        self.assertEqual((seq, ack, echo[20:]), (server_seq + 1, 106, b"hello"))
        self.tcp(106, seq + 5, 0x11)
        _, fin = self.response(6)
        self.assertEqual((fin[13], struct.unpack_from("!II", fin, 4)), (0x11, (seq + 5, 107)))


if __name__ == "__main__":
    unittest.main()
