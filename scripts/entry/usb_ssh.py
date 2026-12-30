# SPDX-License-Identifier: BSD-2-Clause-Patent
"""OpenSSH ProxyCommand for the K70U WinUSB link. Stdio carries only SSH bytes."""
import argparse
from collections import deque
import os
from queue import Empty, Queue
import secrets
import struct
import sys
from threading import Thread
import time

from usb_debug import (LOCAL, PEER, arp, checksum, connect, exchange, ip_packet,
                       ip_payload, resolve)

FIN, SYN, RST, PSH, ACK = 1, 2, 4, 8, 16
MASK = (1 << 32) - 1
MSS = 1200


def pseudo(src, dst, size):
    return src + dst + struct.pack("!BBH", 0, 6, size)


def signed(n):
    return ((n + (1 << 31)) & MASK) - (1 << 31)


class Stream:
    """Single fixed TCP peer on a private USB cable, bounded in-order queues."""

    def __init__(self, send, write, remote_port=22):
        if remote_port not in (22, 2222):
            raise ValueError("expected the standard or unprivileged lab SSH port")
        self.remote_port = remote_port
        self.send, self.write = send, write
        self.port = 49152 + secrets.randbelow(16384)
        self.seq = secrets.randbits(32)
        self.rcv = None
        self.pending = deque()
        self.window = 0
        self.mss = 536
        self.fin = self.closed = False
        self.retries = 0
        self.sent = 0
        self.queue(SYN)

    def packet(self, seq, flags, data):
        options = struct.pack("!BBH", 2, 4, MSS) if flags & SYN else b""
        header = struct.pack("!HHIIBBHHH", self.port, self.remote_port, seq & MASK,
                             (self.rcv or 0) & MASK, (5 + len(options)//4) << 4,
                             flags, 16384, 0, 0)
        segment = header + options + data
        check = checksum(pseudo(LOCAL, PEER, len(segment)) + segment)
        return ip_packet(6, segment[:16] + struct.pack("!H", check) + segment[18:])

    def queue(self, flags, data=b""):
        if not self.pending:
            self.sent = time.monotonic()
        self.pending.append((self.seq, flags, data))
        self.seq += len(data) + int(bool(flags & (SYN | FIN)))
        self.send(self.packet(*self.pending[-1]))

    def capacity(self):
        if self.fin or self.rcv is None:
            return 0
        outstanding = self.seq - self.pending[0][0] if self.pending else 0
        return max(0, min(self.mss, min(4*self.mss, self.window) - outstanding))

    def push(self, data):
        size = min(self.capacity(), len(data))
        if size:
            self.queue(ACK | PSH, data[:size])
        return data[size:]

    def finish(self):
        if not self.fin:
            self.queue(ACK | FIN)
            self.fin = True

    def tick(self):
        if not self.pending or time.monotonic() - self.sent < min(.25 * 2**self.retries, 2):
            return
        if self.retries >= 7:
            raise TimeoutError("USB SSH endpoint did not acknowledge the stream")
        self.send(self.packet(*self.pending[0]))
        self.retries += 1
        self.sent = time.monotonic()

    def receive(self, frame):
        seg = ip_payload(frame, 6)
        if not seg or len(seg) < 20 or checksum(pseudo(PEER, LOCAL, len(seg)) + seg):
            return
        src, dst, seq, ack, off, flags, win = struct.unpack_from("!HHIIBBH", seg)
        start = (off >> 4)*4
        if (src, dst) != (self.remote_port, self.port) or not 20 <= start <= len(seg):
            return
        if flags & RST:
            if ((self.rcv is None and flags & ACK and ack == (self.seq & MASK)) or
                    (self.rcv is not None and seq == (self.rcv & MASK))):
                raise ConnectionRefusedError("USB peer reset the SSH connection")
            return
        if not flags & ACK:
            return
        absolute = self.seq + signed(ack - self.seq)
        if absolute > self.seq or absolute < (self.pending[0][0] if self.pending else self.seq):
            return
        if self.rcv is None:
            if not flags & SYN or absolute != self.seq:
                return
            self.rcv = seq + 1
            if start >= 24 and seg[20:22] == b"\x02\x04":
                self.mss = min(MSS, max(1, int.from_bytes(seg[22:24], "big")))
        elif flags & SYN or signed(seq - self.rcv):
            self.send(self.packet(self.seq, ACK, b""))
            return
        self.window = win
        while self.pending and self.pending[0][0] < absolute:
            begin, bits, payload = self.pending.popleft()
            if absolute < begin + len(payload):
                self.pending.appendleft((absolute, bits, payload[absolute-begin:]))
            self.sent, self.retries = time.monotonic(), 0
        payload = seg[start:]
        if payload and not self.closed:
            self.write(payload)
            self.rcv += len(payload)
        if flags & FIN:
            self.rcv += 1
            self.closed = True
        if flags & (SYN | FIN) or payload:
            self.send(self.packet(self.seq, ACK, b""))
        if self.closed:
            self.finish()


def pump(link, port=22):
    incoming = Queue(maxsize=8)

    def read_input():
        while True:
            chunk = os.read(sys.stdin.fileno(), MSS)
            incoming.put(chunk)
            if not chunk:
                return

    def output(chunk):
        sys.stdout.buffer.write(chunk)
        sys.stdout.buffer.flush()

    exchange(link, arp(), None)
    link.read_timeout(8)
    stream = Stream(link.send, output, port)
    Thread(target=read_input, daemon=True).start()
    buf = None
    while not stream.closed or stream.pending:
        while stream.capacity():
            if buf is None:
                try:
                    buf = incoming.get_nowait()
                except Empty:
                    break
            if not buf:
                stream.finish()
                break
            buf = stream.push(buf) or None
        try:
            frame = link.receive()
        except OSError as exc:
            if getattr(exc, "winerror", None) != 121:
                raise
        else:
            resolve(link, frame)
            stream.receive(frame)
        stream.tick()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wait", type=float, default=0)
    parser.add_argument("--port", type=int, choices=(22, 2222), default=22,
                        help="use 2222 for the unprivileged mobile service")
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("requires Windows WinUSB")
    import msvcrt
    for stream in (sys.stdin, sys.stdout):
        msvcrt.setmode(stream.fileno(), os.O_BINARY)
    link = connect(args.wait)
    try:
        pump(link, args.port)
    finally:
        link.close()


if __name__ == "__main__":
    try:
        main()
    except OSError as exc:
        sys.exit(f"USB SSH transport: {exc}")
