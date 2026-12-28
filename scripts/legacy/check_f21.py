"""Emulate the K70U-F21/F22/F23 development kernel before it enables translation."""
import argparse
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X20, UC_ARM64_REG_PC
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "entry"))
from check_f02 import BASE, STOP, RING
from f21_trace import trace
from strict_fileset import require
from f02_trace import ENTRY

TOP, AO = 0x100000c0, 0x112b8004


def exercise(image, registers, start, size, sig, expected):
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
    for page in {addr & ~4095 for addr in registers}:
        u.mem_map(page, 4096)
        u.hook_add(UC_HOOK_MEM_READ, lambda _, a, p, n, v, c: reads.append((p, n)),
                   begin=page, end=page+4095)
        u.hook_add(UC_HOOK_MEM_WRITE, lambda _, a, p, n, v, c: writes.append(p),
                   begin=page, end=page+4095)
    for address, value in registers.items():
        u.mem_write(address, struct.pack("<I", value))
    u.emu_start(BASE+ENTRY, STOP, count=150000)
    require(u.reg_read(UC_ARM64_REG_PC) == STOP and u.reg_read(UC_ARM64_REG_X20) == args,
            "startup did not reach TCR with original arguments")
    require(not writes and reads == [(p, 4) for p in registers][:len(expected)//16], "unexpected MMIO")
    if expected:
        total = start + len(expected)
        prefix = struct.pack("<III", sig, total, total) + b"old" + expected
    require(u.mem_read(RING, len(prefix)) == prefix, "unexpected pmsg bytes")


def check(image, top, ao, start, size, sig, expected):
    exercise(image, {TOP: top, AO: ao}, start, size, sig, expected)


def power_cases(image):
    fields = ("TOP", "AO_", "PWR", "PHY", "PDN", "CAP", "VER", "HCE",
              "HCS", "MEM", "TRL", "TDB", "TMR", "MDB")
    normal = {TOP: 0x07050202, AO: 0, 0x1c001e14: 0xc000000d, 0x1c001e18: 0xc000000d,
              0x112bb004: 0, 0x112b0000: 0x55c7051f, 0x112b0008: 0x400,
              0x112b0034: 1, 0x112b0030: 0xf, 0x112b0300: 0, 0x112b0060: 1,
              0x112b0058: 0x80000000, 0x112b0080: 1, 0x112b0078: 0x80}
    good = 0x43474244
    for count, value in ((14, None), (1, 1<<31), (1, 1<<23), (2, 0x100),
                         (3, 0x80000000), (4, 0x40000000), (5, 8),
                         (6, 0xffffffff), (8, 0), (10, 1)):
        regs = normal.copy()
        if value is not None:
            regs[list(normal)[count-1]] = value
        expected = "".join(f"F22:{key}{v:08x}\n" for key, v in
                           list(zip(fields, regs.values()))[:count]).encode()
        exercise(image, regs, 3, 3, good, expected)
    exercise(image, normal, 0x7ff00, 0x7ff00, good, b"")
    print("F22 reached TCR, 11 cases with exact read boundaries, no MMIO writes")


def reference_cases(image):
    # First eight values captured on F22. Last three are synthetic.
    fields = ("TOP", "AO_", "PWR", "PHY", "PDN", "CAP", "VER", "HCE", "REF", "XOU", "IPV")
    normal = {TOP: 0x07050202, AO: 0, 0x1c001e14: 0xe2f3000d, 0x1c001e18: 0xe2f3000d,
              0x112bb004: 0, 0x112b0000: 0x55c7051f, 0x112b0008: 0x400,
              0x112b0034: 0, 0x112b0144: 3, 0x112b0140: 0x80, 0x112b2240: 0x12345678}
    good = 0x43474244
    cases = ((11, None), (1, 1<<31), (1, 1<<23), (2, 0x100), (3, 0x80000000),
             (4, 0x40000000), (5, 8), (6, 0xffffffff), (7, 0x300), (8, 1), (8, 2))
    for count, value in cases:
        regs = normal.copy()
        if value is not None:
            regs[list(normal)[count-1]] = value
        expected = "".join(f"F23:{key}{v:08x}\n" for key, v in
                           list(zip(fields, regs.values()))[:count]).encode()
        exercise(image, regs, 3, 3, good, expected)
    exercise(image, normal, 0x7ff00, 0x7ff00, good, b"")
    print("F23 reached TCR, 12 cases with exact read boundaries, no MMIO writes")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("kernel", "native", "zig"):
        p.add_argument(name, type=Path)
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--f22", action="store_true")
    mode.add_argument("--f23", action="store_true")
    a = p.parse_args()
    if a.f23:
        reference_cases(trace(a.kernel.read_bytes(), a.native.read_bytes(), a.zig, power=True, refclk=True))
        raise SystemExit(0)
    if a.f22:
        power_cases(trace(a.kernel.read_bytes(), a.native.read_bytes(), a.zig, power=True))
        raise SystemExit(0)
    data = trace(a.kernel.read_bytes(), a.native.read_bytes(), a.zig)
    good = 0x43474244
    check(data, 0x0201abcd, 0xfa230001, 3, 3, good, b"F21:TOP0201abcd\nF21:AO_fa230001\n")
    for value in (1 << 31, 1 << 23):
        check(data, value, 0, 3, 3, good, f"F21:TOP{value:08x}\n".encode())
    for start, size, sig in ((3, 3, 0), (3, 4, good), (0x7ffc0, 0x7ffc0, good)):
        check(data, 0, 0, start, size, sig, b"")
    print("F21 reached TCR in six cases with exact MMIO reads and no MMIO writes")
