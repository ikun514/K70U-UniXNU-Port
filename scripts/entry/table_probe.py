#!/usr/bin/env python3
"""Check the K70U bootstrap mappings and optional high-address instruction fetch."""
import argparse
from pathlib import Path
import struct

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_INTR
import unicorn.arm64_const as ac
from pack import (BASE, BANNER, BANNER_TEMPLATE, STUB, XNU, PC, START, TABLE_EXIT, TRANSLATE_EXIT,
                  LINUX_PC, TABLE_ROOT, TABLE_WINDOW, VM, decode, require, branch, stage)

DT = 0x47c80000
SIZE = 34 * 4096


def exit_point(raw):
    if raw[STUB-BASE+0x32c:STUB-BASE+0x330] == b"MMU1":
        return TRANSLATE_EXIT
    return TABLE_EXIT


def expected_tables():
    result = bytearray(SIZE)
    for index, addr in enumerate((XNU, VM)):
        offset = (2 + index) * 4096
        root_entry = index * 4096 + ((addr >> 30) & 255) * 8
        struct.pack_into("<Q", result, root_entry, (TABLE_ROOT + offset) | 3)
        for i in range(TABLE_WINDOW >> 21):
            block = ((addr >> 21) & 511) + i
            value = (((XNU >> 21) + i) << 21) | 0x40000000000601
            struct.pack_into("<Q", result, offset + block*8, value)
    return result


def payload(image, kernel):
    size, = struct.unpack_from("<I", image, 8)
    raw = decode(image[4096:4096+size])
    require(len(raw) == XNU-BASE+TABLE_WINDOW == struct.unpack_from("<Q", raw, 16)[0], "span")
    label = BANNER_TEMPLATE.replace(b"000000", image[53:59])
    require(raw[BANNER:BANNER+28] == label and raw.count(label) == 2
            and label[:16]+b"T:" not in raw, "expected an unexecuted marker")
    require(raw[STUB-BASE+0x328:STUB-BASE+0x32c] == b"PT12", "probe mode")
    stop = exit_point(raw)
    native = stage(kernel, tables=True, translate=stop == TRANSLATE_EXIT)
    require(raw[XNU-BASE+START:XNU-BASE+stop] == native[START:stop],
            "unexpected native bootstrap instructions")
    for src, dst in ((BASE+4, STUB), (STUB+0x320, XNU+PC), (XNU+PC, XNU+START),
                     (XNU+stop, STUB+0x200), (STUB+0x324, LINUX_PC)):
        require(raw[src-BASE:src-BASE+4] == branch(src, dst), "control transfer")
    return raw, label


def simulate(raw, corrupt=False):
    stop = exit_point(raw)
    vector = raw[STUB-BASE+0x330:STUB-BASE+0x334] == b"SVC1"
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(ac.UC_CPU_ARM64_MAX)
    # Match the AArch64 non-secure EL1 context in the original entry emulator.
    cpu.cpr_write(3, 6, 1, 1, 0, 0x401)
    cpu.cpr_write(3, 4, 1, 1, 0, 0x80000000)
    cpu.reg_write(ac.UC_ARM64_REG_PSTATE, 0x3c5)
    cpu.reg_write(ac.UC_ARM64_REG_SP, 0x84000)
    saved = {(3, 0, 12, 0, 0): 0x4000, (3, 0, 4, 1, 0): 0x45000,
             (3, 3, 13, 0, 2): 0x1234, (3, 3, 13, 0, 3): 0x5678}
    for fields, value in saved.items():
        cpu.cpr_write(*fields, value)
    for key in ((3, 0, 2, 0, 0), (3, 0, 2, 0, 1), (3, 0, 2, 0, 2),
                (3, 0, 10, 2, 0), (3, 0, 1, 0, 0)):
        saved[key] = cpu.cpr_read(*key)
    cpu.mem_map(BASE, len(raw), 5)
    cpu.mem_write(BASE, bytes(raw))
    for addr, size in ((BASE+(BANNER & ~4095), 4096), (STUB+0x3000, 4096), (TABLE_ROOT, SIZE)):
        cpu.mem_protect(addr, size, 3)
    cpu.mem_write(TABLE_ROOT, b"\xa5"*SIZE)
    cpu.reg_write(ac.UC_ARM64_REG_X0, DT)
    hits = []
    translated = []

    def trace(cpu, pc, size, arg):
        hits.append(pc)
        if corrupt and pc == XNU+stop:
            cpu.mem_write(TABLE_ROOT+0x31c0+40, bytes(8))

    cpu.hook_add(UC_HOOK_CODE, trace, begin=XNU+PC, end=XNU+stop+4)
    if stop == TRANSLATE_EXIT:
        high = VM - (XNU-STUB) + 0x680

        def inspect_alias(cpu, pc, size, arg):
            require(cpu.cpr_read(3, 0, 1, 0, 0) & 1, "SCTLR.M")
            require(cpu.cpr_read(3, 0, 2, 0, 0) == TABLE_ROOT
                    and cpu.cpr_read(3, 0, 2, 0, 1) == TABLE_ROOT+4096, "TTBRs")
            translated.append(pc)

        cpu.hook_add(UC_HOOK_CODE, inspect_alias, begin=high, end=high+(0x380 if vector else 16))
        if vector:
            # Unicorn reports SVC to the host. Supply exception entry only.
            # The vector branch, handler, ERET and resumed code are executed.
            def enter(cpu, event, arg):
                resume = cpu.reg_read(ac.UC_ARM64_REG_PC)
                base = cpu.cpr_read(3, 0, 12, 0, 0)
                require(event == 2 and resume == high+32 and base == high+0x180,
                        f"unexpected interrupt {event} at {resume:#x}")
                cpu.cpr_write(3, 0, 5, 2, 0, 0x56007205)
                cpu.cpr_write(3, 0, 4, 0, 1, resume)
                cpu.cpr_write(3, 0, 4, 0, 0, cpu.reg_read(ac.UC_ARM64_REG_PSTATE))
                cpu.reg_write(ac.UC_ARM64_REG_PC, base+0x200)

            cpu.hook_add(UC_HOOK_INTR, enter)
    cpu.emu_start(BASE, LINUX_PC, count=100000)
    require(cpu.reg_read(ac.UC_ARM64_REG_PC) == LINUX_PC, "no return")
    require(cpu.reg_read(ac.UC_ARM64_REG_SP) == 0x84000
            and cpu.reg_read(ac.UC_ARM64_REG_PSTATE) & 0x3cf == 0x3c5, "EL1 stack or DAIF")
    require(all(cpu.cpr_read(*key) == value for key, value in saved.items()), "banked state")
    require([cpu.reg_read(ac.UC_ARM64_REG_X0+i) for i in range(4)] == [DT, 0, 0, 0], "Linux ABI")
    require(hits[0] == XNU+PC and hits[-1] == XNU+stop
            and hits.count(0x429500e4) == SIZE//8
            and hits.count(0x429501c4) == hits.count(0x42950260) == 12, "native table loops")
    result = bytes(cpu.mem_read(BASE+BANNER+16, 10))
    if not corrupt:
        require(cpu.mem_read(TABLE_ROOT, SIZE) == expected_tables(), "table contents")
    if stop == TRANSLATE_EXIT:
        if vector and not corrupt:
            require(translated[:9] == [*range(high, high+32, 4), high+0x380]
                    and translated[9] == high+0x80 and translated[-6:] == list(range(high+32, high+56, 4)),
                    f"unexpected vector trace {translated}")
        else:
            require(translated == ([] if corrupt else list(range(high, high+20, 4))),
                    f"unexpected high address trace {translated}")
    expected = b"H:07000681" if stop == TRANSLATE_EXIT else b"T:43a00601"
    if vector:
        expected = b"S:56007205"
    require(result == (b"B:pending!" if corrupt else expected), f"unexpected stage {result}")
    print(f"{len(hits)} native PCs including exit, 12 pairs, {result.decode()}, Linux ABI restored")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boot", type=Path)
    parser.add_argument("kernel", type=Path)
    args = parser.parse_args()
    data, _ = payload(args.boot.read_bytes(), args.kernel.read_bytes())
    simulate(data)
    simulate(data, corrupt=True)
