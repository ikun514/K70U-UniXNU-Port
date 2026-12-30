# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host test for the OpenSSH byte stream over the private ECM lab wire."""
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
import usb_debug as net
import usb_ssh as tcp


class Session(unittest.TestCase):
    def setUp(self):
        self.wire = []
        self.output = bytearray()
        with patch.object(tcp.secrets, "randbits", return_value=0xfffe):
            self.s = tcp.Stream(self.wire.append, self.output.extend)
        self.peer = 0xfffffffa

    def send(self, flags, payload=b"", *, ack=None, seq=None, win=8192, src=22):
        seq = self.peer if seq is None else seq
        ack = self.s.seq if ack is None else ack
        opt = b"\x02\x04\x04\xb0" if flags & tcp.SYN else b""
        hdr = struct.pack("!HHIIBBHHH", src, self.s.port, seq & tcp.MASK,
                          ack & tcp.MASK, (5+len(opt)//4) << 4, flags, win, 0, 0)
        seg = hdr + opt + payload
        check = net.checksum(tcp.pseudo(net.PEER, net.LOCAL, len(seg)) + seg)
        seg = seg[:16] + struct.pack("!H", check) + seg[18:]
        with patch.multiple(net, HOST=net.DEVICE, DEVICE=net.HOST, LOCAL=net.PEER, PEER=net.LOCAL):
            frame = net.ip_packet(6, seg)
        self.s.receive(frame)
        return frame

    def handshake(self):
        self.assertEqual(self.wire[0][47], tcp.SYN)
        self.send(tcp.SYN | tcp.ACK)
        self.peer += 1
        self.assertEqual(self.s.capacity(), 1200)
        self.assertEqual(self.wire[-1][47], tcp.ACK)

    def test_stream(self):
        self.handshake()
        banner = b"SSH-2.0-Test\r\n"
        frame = self.send(tcp.ACK, banner)
        self.peer += len(banner)
        self.s.receive(frame)
        self.assertEqual(self.output, banner)
        self.send(tcp.ACK, b"late", seq=self.peer+10)
        self.assertEqual(self.output, banner)
        payload = bytes(range(256))*15
        rest = payload
        while rest:
            rest = self.s.push(rest)
        self.assertEqual(b"".join(p[54:] for p in self.wire[-4:]), payload)
        for p in self.wire[-4:]:
            self.assertFalse(net.checksum(tcp.pseudo(net.LOCAL, net.PEER, len(p)-34) + p[34:]))
        self.send(tcp.ACK, ack=self.s.seq-10)
        self.s.sent -= 1
        self.s.tick()
        self.assertEqual(self.wire[-1][54:], payload[-10:])
        self.send(tcp.ACK, win=0)
        self.assertEqual(self.s.capacity(), 0)
        self.send(tcp.ACK | tcp.FIN)
        self.assertTrue(self.s.closed and self.s.fin)
        self.peer += 1
        self.send(tcp.ACK)
        self.assertFalse(self.s.pending)

    def test_mobile_port(self):
        self.s = tcp.Stream(self.wire.append, self.output.extend, 2222)
        self.assertEqual(struct.unpack_from("!H", self.wire[-1], 36)[0], 2222)
        self.send(tcp.RST | tcp.ACK)
        self.assertIsNone(self.s.rcv)
        self.send(tcp.SYN | tcp.ACK, src=2222)
        self.peer += 1
        self.send(tcp.ACK, b"SSH-2.0-test\r\n", src=2222)
        self.assertEqual(self.output, b"SSH-2.0-test\r\n")

    def test_peer_not_listening(self):
        with self.assertRaises(ConnectionRefusedError):
            self.send(tcp.RST | tcp.ACK)

    def test_incomplete_handshake(self):
        self.send(tcp.SYN | tcp.ACK, ack=0)
        self.assertIsNone(self.s.rcv)
        self.s.sent -= 10
        self.s.tick()
        self.assertEqual(self.wire[-1][34:], self.wire[0][34:])


if __name__ == "__main__":
    unittest.main()
