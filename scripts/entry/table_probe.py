#!/usr/bin/env python3
"""Check the K70U bootstrap mappings and optional high-address instruction fetch."""
import argparse
from pathlib import Path
import runpy
import struct

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_WRITE
from unicorn import UC_HOOK_MEM_READ
import unicorn.arm64_const as ac
from pack import (BASE, BANNER, BANNER_TEMPLATE, STUB, XNU, PC, START, TABLE_EXIT, TRANSLATE_EXIT,
                  LINUX_PC, TABLE_ROOT, TABLE_WINDOW, VM, decode, require, branch, stage,
                  ARM_INIT, FRAME_EXIT, SYNC_EXIT, PLATFORM_EXIT, CLOCK_EXIT, STARTS, adapt)

DT = 0x47c80000
SIZE = 34 * 4096


def exit_point(raw):
    if raw[STUB-BASE+0x32c:STUB-BASE+0x334] == b"MMU1CLK1":
        return CLOCK_EXIT
    if raw[STUB-BASE+0x32c:STUB-BASE+0x334] in (b"MMU1PE01", b"MMU1LOG1"):
        return PLATFORM_EXIT
    if raw[STUB-BASE+0x32c:STUB-BASE+0x334] == b"MMU1NAT1":
        return FRAME_EXIT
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


def check_test_adt(blob):
    # The native-only payload has no TrustCache entry. F08 added one
    # 40-byte property in the standalone generator as well.
    require(len(blob) in (13960, 14000), "unexpected test ADT length")
    read_adt = runpy.run_path(str(Path(__file__).parents[1] / "check-iphone-adt.py"))["read_adt"]
    nodes = read_adt(blob)
    gic = nodes["/device-tree/arm-io/intc"]
    handle = gic["phandle"]
    require(b"xiaomi,rothko" in nodes["/device-tree"]["compatible"].split(b"\0")
            and len(handle) == 4 and any(handle) and handle == gic["interrupt-parent"]
            and ("AAPL,phandle" not in gic if len(blob) == 13960 else gic.get("AAPL,phandle") == handle)
            and set(nodes["/device-tree/chosen/memory-map"]) == {"name"}, "unexpected test ADT")


def payload(image, kernel):
    size, = struct.unpack_from("<I", image, 8)
    raw = decode(image[4096:4096+size])
    require(len(raw) == XNU-BASE+TABLE_WINDOW == struct.unpack_from("<Q", raw, 16)[0], "span")
    label = BANNER_TEMPLATE.replace(b"000000", image[53:59])
    require(raw[BANNER:BANNER+28] == label and raw.count(label) == 2
            and label[:16]+b"T:" not in raw, "expected an unexecuted marker")
    require(raw[STUB-BASE+0x328:STUB-BASE+0x32c] == b"PT12", "probe mode")
    stop = exit_point(raw)
    platform = stop in (PLATFORM_EXIT, CLOCK_EXIT)
    native = stage(kernel, tables=True, translate=stop != TABLE_EXIT,
                   native=stop == FRAME_EXIT or platform, platform=platform, clock=stop == CLOCK_EXIT)
    if platform:
        table = adapt(kernel, native, VM, STUB+STARTS-XNU)
        pos = STUB-BASE+STARTS
        require(raw[pos:pos+4096] == table.ljust(4096, b"\0"), "thread starts")
        adt, length = struct.unpack_from("<QI", raw, STUB-BASE+4096+96)
        require(adt == VM+len(native), "unexpected ADT address")
        start = XNU-BASE+len(native)
        require(length <= 0x4000 and start+length <= len(raw), "truncated test ADT")
        check_test_adt(raw[start:start+length])
    require(raw[XNU-BASE:XNU-BASE+len(native)] == native, "unexpected staged kernel")
    if stop == FRAME_EXIT:
        require(raw[XNU-BASE+SYNC_EXIT:XNU-BASE+SYNC_EXIT+4] == branch(XNU+SYNC_EXIT, STUB+0x800),
                "vector return")
    for src, dst in ((BASE+4, STUB), (STUB+0x320, XNU+PC), (XNU+PC, XNU+START),
                     (XNU+stop, STUB+(0x680 if stop == FRAME_EXIT or platform else 0x200)),
                     (STUB+0x324, LINUX_PC)):
        require(raw[src-BASE:src-BASE+4] == branch(src, dst), "control transfer")
    return raw, label


def model_refresh(cpu, ambiguous, samples=None):
    writes = []
    banks = [0x14001000, 0x14201000, 0x14401000, 0x14601000]
    dsi, ovl = 0x1420a000, 0x14402000
    for base in banks+[dsi, ovl]:
        cpu.mem_map(base, 4096, 3)
        def collect(c, access, addr, size, value, arg):
            writes.append((addr, size, value))
        cpu.hook_add(UC_HOOK_MEM_WRITE, collect, begin=base, end=base+4095)

    def reg(addr, value):
        cpu.mem_write(addr, struct.pack("<I", value))

    for i in range(1+int(ambiguous)):
        reg(banks[1]+0x30+i*32, 0x8000)
        reg(banks[2]+0x30+i*32, 1)
    if samples is not None:
        sequence = iter(samples)
        def busy(c, access, addr, size, value, arg):
            reg(dsi+12, next(sequence, samples[-1]) << 31)
        cpu.hook_add(UC_HOOK_MEM_READ, busy, begin=dsi+12, end=dsi+12)
    reg(ovl+12, 1)
    reg(ovl+32, (2712 << 16) | 1220)
    reg(ovl+0x2c, 3)
    for i, addr in enumerate((0xfd91f000, 0xfe612000)):
        r = ovl+i*32
        reg(r+0x30, 0x10021ff)
        reg(r+0x38, (2712 << 16) | 1220)
        reg(r+0x44, 4992)
        reg(r+0xf40, addr)
    return writes


def simulate(raw, corrupt=False, fdt=None, ambiguous=False, stuck=False):
    stop = exit_point(raw)
    vector = raw[STUB-BASE+0x330:STUB-BASE+0x334] == b"SVC1"
    platform = stop in (PLATFORM_EXIT, CLOCK_EXIT)
    logo = raw[STUB-BASE+0x330:STUB-BASE+0x334] == b"LOG1"
    frame = stop == FRAME_EXIT or platform
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(ac.UC_CPU_ARM64_MAX)
    # Match the AArch64 non-secure EL1 context in the original entry emulator.
    cpu.cpr_write(3, 6, 1, 1, 0, 0x401 | (3 << 16 if frame else 0))
    cpu.cpr_write(3, 4, 1, 1, 0, 0x80000000 | (3 << 40 if frame else 0))
    cpu.reg_write(ac.UC_ARM64_REG_PSTATE, 0x3c5)
    cpu.reg_write(ac.UC_ARM64_REG_SP, 0x84000)
    saved = {(3, 0, 12, 0, 0): 0x4000, (3, 0, 4, 1, 0): 0x45000,
             (3, 3, 13, 0, 2): 0x1234, (3, 3, 13, 0, 3): 0x5678}
    if stop == CLOCK_EXIT:
        saved[(3, 0, 13, 0, 1)] = 0x125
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
    if logo:
        activity = raw[BANNER+9:BANNER+15] == b"b1720a"
        refresh = activity or raw[BANNER+9:BANNER+15] == b"b17209"
        if refresh:
            samples = (1,) if stuck else (0, 1, 0)
            writes = model_refresh(cpu, ambiguous, samples if activity else None)
        require(fdt and 40 <= len(fdt) <= 0x400000, "need live FDT on stdin")
        cpu.mem_map(DT, 0x400000, 1)
        cpu.mem_write(DT, fdt)
        cpu.mem_map(0xfd91f000, 2*0xcf3000, 3)

        def omit_delay(cpu, pc, size, arg):
            # Model a zero timer frequency only after both readbacks.
            cpu.reg_write(ac.UC_ARM64_REG_X9 if activity else ac.UC_ARM64_REG_X10, 0)

        delay = 0x43bd0624 if refresh else 0x43bd04bc
        cpu.hook_add(UC_HOOK_CODE, omit_delay, begin=delay, end=delay)
    if platform:
        cpu.mem_protect(0x425a0000, 0x130000, 3)
        cpu.mem_protect(0x43030000, 0x234000, 3)
        # Native early text updates followed by IC IVAU at 0x42967368.
        for addr in (0x427d3000, 0x42966000):
            cpu.mem_protect(addr, 4096, 7)
    if frame:
        for addr in (0x43044000, 0x43253000, 0x4325b000):
            cpu.mem_protect(addr, 4096, 3)
        for key in ((3, 0, 1, 0, 2), (3, 0, 13, 0, 4)):
            saved[key] = cpu.cpr_read(*key)
    cpu.reg_write(ac.UC_ARM64_REG_X0, DT)
    hits = []
    translated = []
    exception_sp = []

    def trace(cpu, pc, size, arg):
        hits.append(pc)
        if frame and pc == 0x429500bc:
            exception_sp.append(cpu.reg_read(ac.UC_ARM64_REG_SP))
        if corrupt and not frame and pc == XNU+stop:
            cpu.mem_write(TABLE_ROOT+0x31c0+40, bytes(8))

    cpu.hook_add(UC_HOOK_CODE, trace, begin=XNU+PC, end=XNU+stop+4)
    if platform:
        def platform_step(cpu, pc, size, arg):
            translated.append(pc)
            if pc == VM+CLOCK_EXIT and corrupt:
                cpu.mem_write(0x43140310, struct.pack("<I", 24000000))
            elif pc == VM+PLATFORM_EXIT and corrupt and stop == PLATFORM_EXIT:
                cpu.mem_write(0x42664888, bytes(8))

        milestones = [VM+ARM_INIT, VM+0x42774c14-XNU, VM+0x43023c58-XNU,
                      VM+0x42fb65c4-XNU, VM+0x42fb332c-XNU, VM+PLATFORM_EXIT, VM-0x4000+0x680]
        if stop == CLOCK_EXIT:
            milestones[-1:-1] = [VM+p-XNU for p in (0x42953220, 0x429541a4, 0x4301b65c,
                                   0x42950938, 0x4293ff24, 0x4295af30, XNU+CLOCK_EXIT)]
        for addr in milestones:
            cpu.hook_add(UC_HOOK_CODE, platform_step, begin=addr, end=addr)
    elif frame:
        high = VM - (XNU-STUB)

        def step(cpu, pc, size, arg):
            require(cpu.cpr_read(3, 0, 1, 0, 0) & 5 == 5, "native MMU and data cache")
            translated.append(pc)

        def enter_native(cpu, event, arg):
            resume = cpu.reg_read(ac.UC_ARM64_REG_PC)
            base = cpu.cpr_read(3, 0, 12, 0, 0)
            state = cpu.reg_read(ac.UC_ARM64_REG_PSTATE)
            require(event == 2 and resume == high+0x704 and base == VM+0x545000
                    and state & 15 == 4, f"unexpected interrupt {event} at {resume:#x}")
            cpu.cpr_write(3, 0, 5, 2, 0, 0x56007206 ^ int(corrupt))
            cpu.cpr_write(3, 0, 4, 0, 1, resume)
            cpu.cpr_write(3, 0, 4, 0, 0, state)
            # Unicorn's direct PSTATE write does not bank the active SP.
            user_sp = cpu.reg_read(ac.UC_ARM64_REG_SP)
            cpu.reg_write(ac.UC_ARM64_REG_PSTATE, 0x3c5)
            cpu.cpr_write(3, 0, 4, 1, 0, user_sp)
            cpu.reg_write(ac.UC_ARM64_REG_SP, exception_sp[0])
            cpu.reg_write(ac.UC_ARM64_REG_PC, base)

        cpu.hook_add(UC_HOOK_CODE, step, begin=high, end=VM+FRAME_EXIT)
        cpu.hook_add(UC_HOOK_INTR, enter_native)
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
    cpu.emu_start(BASE, LINUX_PC, count=32000000 if logo else 12000000 if platform else 100000)
    require(cpu.reg_read(ac.UC_ARM64_REG_PC) == LINUX_PC, "no return")
    require(cpu.reg_read(ac.UC_ARM64_REG_SP) == 0x84000
            and cpu.reg_read(ac.UC_ARM64_REG_PSTATE) & 0x3cf == 0x3c5, "EL1 stack or DAIF")
    require(all(cpu.cpr_read(*key) == value for key, value in saved.items()), "banked state")
    require([cpu.reg_read(ac.UC_ARM64_REG_X0+i) for i in range(4)] == [DT, 0, 0, 0], "Linux ABI")
    require(hits[0] == XNU+PC and hits[-1] == (0x42950450 if frame else XNU+stop)
            and hits.count(0x429500e4) == SIZE//8
            and hits.count(0x429501c4) == hits.count(0x42950260) == 12, "native table loops")
    result = bytes(cpu.mem_read(BASE+BANNER+16, 10))
    if not corrupt or frame:
        require(cpu.mem_read(TABLE_ROOT, SIZE) == expected_tables(), "table contents")
    if platform:
        require(translated == milestones, f"platform milestones {translated}")
        if stop == CLOCK_EXIT:
            require(result == (b"R:08020018" if corrupt else b"K:0802000d"), f"clock {result}")
            print(f"topology, initial thread, rtclock_early_init, {result.decode()}, Linux ABI restored")
            return
        if logo:
            expected = bytearray(0xcf3000)
            if not corrupt:
                expected[:] = b"\x00\x00\x00\xff" * (1248*2720)
                pic = raw[0x3be0000:0x3be4000]
                for y in range(384):
                    pos = ((1194+y)*1248+418)*4
                    expected[pos:pos+384*4] = b"".join(
                        bytes((v, v, v, 255))*3 for v in pic[(y//3)*128:(y//3+1)*128])
            success = b"L:00002d02"
            if refresh:
                success = b"L:20000000" if ambiguous else b"L:80632d02"
                if activity and not ambiguous:
                    success = b"L:a9632d02" if stuck else b"L:a6632d02"
                allowed = [(0x14201020, 4, 1), (0x14401020, 4, 1),
                           (0x1420a000, 4, 0), (0x1420a000, 4, 1)]
                require(writes == ([] if corrupt or ambiguous else allowed), f"display writes {writes}")
            require(result == (b"D:087bc000" if corrupt else success), f"display {result}")
            for base in (0xfd91f000, 0xfe612000):
                require(cpu.mem_read(base, len(expected)) == expected, "display layer pixels")
            print(f"{result.decode()} both boot layers match, Linux ABI restored")
            return
        require(result == (b"D:087bc000" if corrupt else b"P:087bc001"), f"platform result {result}")
        print(f"arm_init, static_if, boot args, PE_init_platform, SecureDTInit, {result.decode()}, Linux ABI restored")
        return
    if frame:
        seq = list(range(VM+ARM_INIT, VM+FRAME_EXIT+4, 4)) + list(range(high+0x680, high+0x704, 4))
        seq += [VM+off for off in (0x545000, 0x546000, 0x546004, 0x546008, SYNC_EXIT-4, SYNC_EXIT)]
        seq += list(range(high+0x800, high+0x838, 4)) + [high+0x704]
        require(translated[:len(seq)] == seq, "arm_init, synchronous vector or ERET")
        require(result == (b"F:56007207" if corrupt else b"N:07e53ff1"), f"frame result {result}")
        print(f"arm_init, EL1t vector, diagnostic ERET, {result.decode()}, Linux ABI restored")
        return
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
    import sys
    fdt = sys.stdin.buffer.read(0x400001) if data[STUB-BASE+0x330:STUB-BASE+0x334] == b"LOG1" else None
    simulate(data, fdt=fdt)
    simulate(data, corrupt=True, fdt=fdt)
    if data[BANNER+9:BANNER+15] in (b"b17209", b"b1720a"):
        simulate(data, ambiguous=True, fdt=fdt)
    if data[BANNER+9:BANNER+15] == b"b1720a":
        simulate(data, stuck=True, fdt=fdt)
