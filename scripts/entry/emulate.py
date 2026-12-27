#!/usr/bin/env python3
"""Exercise the real decompressed entry and return paths under Unicorn 2.1.4."""
import argparse
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_PROT_READ, UC_PROT_EXEC
import unicorn.arm64_const as ac
from pack import BASE, BANNER, BANNER_TEMPLATE, STUB, XNU, PC, START, EXIT, LINUX_PC, decode, require

DT = 0x47c80000


def verify(data, dtb, init_boot):
    kernel_size, = struct.unpack_from("<I", data, 8)
    raw = bytes(decode(data[4096:4096+kernel_size]))
    token = data[44:68]
    require(token[:9] == b"k70u.xnu=" and token[-8:] == b"pending!", "token")
    require(len(raw) == struct.unpack_from("<Q", raw, 16)[0] == 0x3bc0000, "size")
    magic, total, begin, strings, _, _, _, _, _, length = struct.unpack_from(">10I", dtb)
    require(magic == 0xd00dfeed and total == len(dtb) and begin+length <= total, "FDT")
    label = BANNER_TEMPLATE.replace(b"000000", token[9:15])
    banner = raw[BANNER:BANNER+28] == label
    if banner:
        require(raw[STUB-BASE+0x300:STUB-BASE+0x31c] == label, "banner mismatch")
        cases = [(1, 0), (1, 1), (2, 1)]
    else:
        require(init_boot is not None, "init_boot required for the mailbox path")
        cases = [(1, 0), (1, 2), (1, 1), (2, 1)]
    name = dtb.index(b"linux,initrd-end\0", strings) - strings
    header = struct.pack(">III", 3, 4, name)
    at = dtb.index(header, begin, begin+length) + 12
    end, = struct.unpack_from(">I", dtb, at)
    require(0x66f10000 <= end <= 0x6e000000, "unexpected initrd end")
    addr = end-65536
    if not banner:
        size, = struct.unpack_from("<I", init_boot, 12)
        archive = init_boot[4096:4096+size]
        require(archive.count(token) == 1 and size < 32000, "mailbox")
    require(token not in dtb, "expected a clean baseline")
    for el, copies in cases:
        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.ctl_set_cpu_model(ac.UC_CPU_ARM64_MAX)
        cpu.cpr_write(3, 6, 1, 1, 0, 0x401)
        cpu.cpr_write(3, 4, 1, 1, 0, 0x80000000)
        cpu.reg_write(ac.UC_ARM64_REG_PSTATE, 0x3c1 | (el << 2))
        cpu.cpr_write(3, 0, 12, 0, 0, 0x4000)
        cpu.mem_map(BASE, len(raw), UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(BASE, raw)
        cpu.mem_map(DT, 0x400000, UC_PROT_READ)
        cpu.mem_write(DT, dtb)
        if banner:
            addr = BASE + (BANNER & ~4095)
            cpu.mem_protect(addr, 4096, 3)
            if not copies:
                cpu.mem_write(BASE+BANNER, b"?")
            scratch = cpu.mem_read(addr, 4096)
        else:
            cpu.mem_map(addr & ~4095, 0x11000)
            scratch = bytearray(65536)
            offset = len(scratch) - 773 - size*copies
            scratch[offset:offset+size*copies] = archive * copies
            cpu.mem_write(addr, bytes(scratch))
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
            result = f"{0x425b7000 + el:08x}".encode()
            if banner:
                pos = scratch.index(label)
                scratch[pos+16:pos+26] = b"X:" + result
            else:
                pos = scratch.index(token)
                scratch[pos+16:pos+24] = result
                recovered = bytes(cpu.mem_read(addr + offset, size))
                require(decode(recovered) == decode(archive).replace(
                        token, scratch[pos:pos+24]), "mailbox damaged archive")
        else:
            require(not hits, "ran XNU without unique token")
        require(cpu.mem_read(addr, len(scratch)) == scratch, "unexpected write")
        print(f"EL{el}, {copies} markers, {len(hits)} XNU PCs, returned to {LINUX_PC:#x}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("init_boot", type=Path, nargs="?")
    args = parser.parse_args()
    verify(args.image.read_bytes(), sys.stdin.buffer.read(0x400001),
           args.init_boot.read_bytes() if args.init_boot else None)
