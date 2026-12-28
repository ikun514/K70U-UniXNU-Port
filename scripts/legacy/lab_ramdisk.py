#!/usr/bin/env python3
"""Build the private RAM-only PID 1 and a literal return mailbox."""
from pathlib import Path
import struct
import sys
import lz4.block

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "entry"))
from boot_layout import require, PAGE
from pack import BLOCK, MAGIC


def record(ino, name, mode, contents):
    name = name.encode("ascii") + b"\0"
    fields = (ino, mode, 0, 0, 1, 0, len(contents), 0, 0, 0, 0, len(name), 0)
    raw = b"070701" + b"".join(b"%08x" % field for field in fields) + name
    return raw + bytes(-len(raw) % 4) + contents + bytes(-len(contents) % 4)


def ramdisk(init, token):
    require(init.startswith(b"\x7fELF\x02\x01") and struct.unpack_from("<HH", init, 16)
            == (2, 183) and len(init) < 32768, "expected an AArch64 executable")
    off, = struct.unpack_from("<Q", init, 32)
    stride, count = struct.unpack_from("<HH", init, 54)
    require(stride == 56 and count and all(struct.unpack_from("<I", init, off+i*stride)[0]
            not in (2, 3) for i in range(count)), "dynamic init")
    require(len(token) == 24 and token[:9] == b"k70u.xnu=" and token[15:] == b":pending!"
            and token[:16] + b"\0" in init, "marker differs from PID 1")
    raw = (record(1, "init", 0o100755, init) +
           record(2, "k70u-entry", 0o100400, token + b"\n") +
           record(0, "TRAILER!!!", 0, b""))
    raw += bytes(-len(raw) % 512)
    # A single literal-only LZ4 sequence keeps the 8 return bytes independent
    # of all other files. Linux sees a legacy LZ4 archive like the vendor parts.
    n, r = divmod(len(raw)-15, 255)
    block = b"\xf0" + b"\xff"*n + bytes([r]) + raw
    stream = MAGIC + struct.pack("<I", len(block)) + block
    require(stream.count(token) == 1 and len(stream) < PAGE * 10, "ambiguous or large mailbox")
    require(lz4.block.decompress(block, uncompressed_size=BLOCK) == raw, "invalid archive")
    return stream


def init_body(archive):
    header = bytearray(PAGE)
    struct.pack_into("<8s4I", header, 0, b"ANDROID!", 0, len(archive), 0, 1584)
    struct.pack_into("<I", header, 40, 4)
    return bytes(header) + archive + bytes(-len(archive) % PAGE)
