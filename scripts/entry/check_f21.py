"""Emulate the K70U-F21 development kernel before it enables translation."""
import argparse
from pathlib import Path
import struct

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X20, UC_ARM64_REG_PC
from check_f02 import BASE, STOP, RING
from f21_trace import trace
from strict_fileset import require
from f02_trace import ENTRY

TOP, AO = 0x100000c0, 0x112b8004


def check(image, top, ao, start, size, sig, expected):
    args = BASE + len(image)
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(BASE, 0x10000000)
    u.mem_map(RING, 0x80000)
    u.mem_write(BASE, image)
    u.mem_write(args+8, struct.pack("<QQQ", 0xfffffff007004000, BASE, 0x10000000))
    u.reg_write(UC_ARM64_REG_X0, args)
    prefix = struct.pack("<III", sig, start, size) + b"old"
    u.mem_write(RING, prefix)
    reads, writes = [], []
    for address, value in ((TOP, top), (AO, ao)):
        page = address & ~4095
        u.mem_map(page, 4096)
        u.mem_write(address, struct.pack("<I", value))
        u.hook_add(UC_HOOK_MEM_READ, lambda _, a, p, n, v, c: reads.append((p, n)),
                   begin=page, end=page+4095)
        u.hook_add(UC_HOOK_MEM_WRITE, lambda _, a, p, n, v, c: writes.append(p),
                   begin=page, end=page+4095)
    u.emu_start(BASE+ENTRY, STOP, count=150000)
    require(u.reg_read(UC_ARM64_REG_PC) == STOP and u.reg_read(UC_ARM64_REG_X20) == args,
            "startup did not reach TCR with original arguments")
    require(not writes and reads == [(TOP, 4), (AO, 4)][:len(expected)//16], "unexpected MMIO")
    if expected:
        total = start + len(expected)
        prefix = struct.pack("<III", sig, total, total) + b"old" + expected
    require(u.mem_read(RING, len(prefix)) == prefix, "unexpected pmsg bytes")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("kernel", "native", "zig"):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    data = trace(a.kernel.read_bytes(), a.native.read_bytes(), a.zig)
    good = 0x43474244
    check(data, 0x0201abcd, 0xfa230001, 3, 3, good, b"F21:TOP0201abcd\nF21:AO_fa230001\n")
    for value in (1 << 31, 1 << 23):
        check(data, value, 0, 3, 3, good, f"F21:TOP{value:08x}\n".encode())
    for start, size, sig in ((3, 3, 0), (3, 4, good), (0x7ffc0, 0x7ffc0, good)):
        check(data, 0, 0, start, size, sig, b"")
    print("F21 reached TCR in six cases with exact MMIO reads and no MMIO writes")
