#!/usr/bin/env python3
"""Exercise the real decompressed entry and return paths under Unicorn 2.1.4."""
import argparse
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_PROT_READ, UC_PROT_EXEC
import unicorn.arm64_const as ac
from pack import BASE, STUB, XNU, PC, START, EXIT, LINUX_PC, decode, require

DT = 0x47c80000


def verify(data, dtb):
    kernel_size, = struct.unpack_from("<I", data, 8)
    raw = bytes(decode(data[4096:4096+kernel_size]))
    token = data[44:68]
    require(token[:9] == b"k70u.xnu=" and token[-8:] == b"pending!", "token")
    require(len(raw) == struct.unpack_from("<Q", raw, 16)[0] == 0x3bc0000, "size")
    # Supply the bootloader's placeholder in an in-memory copy only.
    magic, total, begin, _, _, _, _, _, _, length = struct.unpack_from(">10I", dtb)
    require(magic == 0xd00dfeed and total == len(dtb) and begin+length <= total, "FDT")
    require(token not in dtb, "expected a clean baseline")
    for el, copies in [(1, 0), (1, 2), (1, 1), (2, 1)]:
        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.ctl_set_cpu_model(ac.UC_CPU_ARM64_MAX)
        cpu.cpr_write(3, 6, 1, 1, 0, 0x401)
        cpu.cpr_write(3, 4, 1, 1, 0, 0x80000000)
        cpu.reg_write(ac.UC_ARM64_REG_PSTATE, 0x3c1 | (el << 2))
        cpu.cpr_write(3, 0, 12, 0, 0, 0x4000)
        cpu.mem_map(BASE, len(raw), UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(BASE, raw)
        cpu.mem_map(DT, 0x400000)
        scratch = bytearray(dtb)
        pos = begin + length - 75
        scratch[pos:pos+24*copies] = token * copies
        cpu.mem_write(DT, bytes(scratch))
        cpu.reg_write(ac.UC_ARM64_REG_X0, DT)
        hits = []
        def trace(cpu, pc, size, arg):
            hits.append(pc)
        cpu.hook_add(UC_HOOK_CODE, trace, begin=XNU+PC, end=XNU+EXIT)
        cpu.emu_start(BASE, LINUX_PC, count=6000000)
        require(cpu.reg_read(ac.UC_ARM64_REG_PC) == LINUX_PC, "did not return")
        require([cpu.reg_read(r) for r in (ac.UC_ARM64_REG_X0, ac.UC_ARM64_REG_X1,
                 ac.UC_ARM64_REG_X2, ac.UC_ARM64_REG_X3)] == [DT, 0, 0, 0], "registers")
        require(cpu.cpr_read(3, 0, 12, 0, 0) == 0x4000, "VBAR")
        if copies == 1:
            require(hits == [XNU+PC, *range(XNU+START, XNU+EXIT+4, 4)], f"trace {hits}")
            scratch[pos+16:pos+24] = f"{0x425b7000 + el:08x}".encode()
        else:
            require(not hits, "ran XNU without unique token")
        require(cpu.mem_read(DT, total) == scratch, "unexpected DT write")
        print(f"EL{el}, {copies} markers, {len(hits)} XNU PCs, returned to {LINUX_PC:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    verify(parser.parse_args().image.read_bytes(), sys.stdin.buffer.read(0x400001))
