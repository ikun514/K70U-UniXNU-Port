"""Exercise F02 cold boot up to TCR_EL1 using Unicorn and a synthetic pmsg ring."""
import argparse

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X20

from pathlib import Path
import struct

from f02_trace import ENTRY, trace
from strict_fileset import require

BASE = 0x4b004000
ARGS = BASE + 0x5940000
RING = 0x480f0000
STOP = BASE + 0x3de12a8


def check(image, sig, start, size, valid):
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(BASE, 0x10000000)
    u.mem_map(RING, 0x80000)
    u.mem_write(BASE, image)
    u.mem_write(ARGS+8, struct.pack("<QQQ", 0xfffffff007004000, BASE, 0x10000000))
    u.reg_write(UC_ARM64_REG_X0, ARGS)
    header = struct.pack("<III", sig, start, size) + b"old"
    u.mem_write(RING, header)
    writes = []
    u.hook_add(UC_HOOK_MEM_WRITE, lambda uc, access, addr, n, val, ctx: writes.append((addr, n)),
               begin=RING, end=RING+0x7ffff)
    u.emu_start(BASE+ENTRY, STOP, count=150000)
    require(u.reg_read(UC_ARM64_REG_PC) == STOP and u.reg_read(UC_ARM64_REG_X20) == ARGS,
            "startup did not reach TCR with the original arguments")
    if valid:
        wanted = struct.pack("<III", sig, 35, 35) + b"oldK70U-F02:STACK!\nK70U-F02:TABLES\n"
        require(u.mem_read(RING, len(wanted)) == wanted and len(writes) == 36, "wrong records")
    else:
        require(not writes, "unexpected pmsg change")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("kernel", "native", "zig"):
        p.add_argument(name, type=Path)
    args = p.parse_args()
    data = trace(args.kernel.read_bytes(), args.native.read_bytes(), args.zig)
    good = 0x43474244
    for case in [(good, 3, 3, True), (0, 3, 3, False), (good, 3, 4, False),
                 (good, 0x7ffe4, 0x7ffe4, False), (good, 0xffffffff, 0xffffffff, False)]:
        check(data, *case)
    print("F02 reached TCR. Both checkpoints and four no-write cases passed.")
