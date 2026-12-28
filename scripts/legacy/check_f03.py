"""Run cold startup and isolated F03 to F25 marker paths, modeling system registers."""
import argparse
from pathlib import Path
import struct
import sys

import capstone
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
import unicorn.arm64_const as ac

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "entry"))
from check_f02 import BASE, RING, STOP
from f03_trace import STORAGE_NAMES, ENTRY, SITES, VM_SITES, BOOT_SITES, IO_SITES, DT_MODES, NOTIFY_REGISTER, ALIAS_CELL, PARENT, STACK_OFFSETS, IO_MAP, PAD, trace
from strict_fileset import require

ROOT = BASE + 0xdf7000
HIGH = 0xfffffff007004000
LEAF = 0x00600000480f0f07


def tables(mapped):
    expected = bytearray(34*4096)
    for high, start in enumerate((BASE, HIGH)):
        table = (2+high)*4096
        struct.pack_into("<Q", expected, high*4096+8*((start >> 30) & 255), (ROOT+table)|3)
        for j in range(128):
            block = ((start >> 21) & 511) + j
            desc = (BASE & ~0x1fffff) + j*0x200000
            struct.pack_into("<Q", expected, table+block*8, desc | 0x40000000000601)
    if mapped:
        struct.pack_into("<Q", expected, 2*4096+512, (ROOT+4*4096)|3)
        struct.pack_into("<Q", expected, 4*4096+1920, LEAF)
    return expected


def run(image, vm=False, boot=False, iokit=False, dt=False, dt_tag="F07"):
    iokit = iokit or dt
    boot = boot or iokit
    cpu = dt_tag in ("F12", "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25")
    sites = DT_MODES[dt_tag] if dt else IO_SITES if iokit else BOOT_SITES if boot else VM_SITES if vm else SITES
    tag = dt_tag if dt else "F06" if iokit else "F05" if boot else "F04" if vm else "F03"
    vm = vm or boot
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(BASE, 0x10000000)
    u.mem_map(RING, 4096)
    u.mem_write(BASE, image)
    args = BASE + len(image)  # DarwinBoot appends arguments after __BOOTDATA
    u.mem_write(args+8, struct.pack("<QQQ", HIGH, BASE, 0x10000000))
    u.reg_write(ac.UC_ARM64_REG_X0, args)
    u.mem_write(RING, struct.pack("<III", 0x43474244, 3, 3)+b"old")
    u.emu_start(BASE+ENTRY, STOP, count=150000)
    require(u.reg_read(ac.UC_ARM64_REG_PC) == STOP, "failed cold path")
    require(u.mem_read(ROOT, 34*4096) == tables(not boot), "unexpected bootstrap mappings")

    # The post-MMU test invokes each marker on its own. Model the translation
    # result from the table checked above, without pretending to run arm_init.
    # Use a second address for the high alias in the Unicorn flat memory model.
    alias = 0x87004000
    u.mem_map(alias, 0x6000000)
    u.mem_write(alias, bytes(u.mem_read(BASE, len(image))))
    io = 0x71000000
    if vm:
        u.mem_map(io, 4096)
        u.reg_write(ac.UC_ARM64_REG_SP, alias+0x5918000)
        def map_io(emu, pc, size, user):
            require(emu.reg_read(ac.UC_ARM64_REG_X0) == RING and
                    emu.reg_read(ac.UC_ARM64_REG_X1) == 4096, "ml_io_map arguments")
            for idx in range(18):
                emu.reg_write(getattr(ac, f"UC_ARM64_REG_X{idx}"), 0xa00+idx)
            emu.reg_write(ac.UC_ARM64_REG_X0, mapped)
            emu.reg_write(ac.UC_ARM64_REG_PC, emu.reg_read(ac.UC_ARM64_REG_X30))
        u.hook_add(UC_HOOK_CODE, map_io, begin=alias+IO_MAP, end=alias+IO_MAP)
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, 0)
    regs = {"sctlr_el1": 1, "ttbr0_el1": ROOT, "par_el1": 0}
    def model(emu, pc, size, user):
        ins = next(cs.disasm(bytes(emu.mem_read(pc, 4)), pc))
        if ins.mnemonic == "mrs" and ins.op_str.split(", ")[1] in regs:
            dst, name = ins.op_str.split(", ")
            emu.reg_write(getattr(ac, "UC_ARM64_REG_"+dst.upper()), regs[name])
        elif ins.mnemonic == "at":
            if tag == "F24" and ins.op_str == "s1e1r, x13":
                require(emu.reg_read(ac.UC_ARM64_REG_X13) == alias + PAD, "wrong trace base")
                regs["par_el1"] = (BASE + PAD) & ~4095
                emu.reg_write(ac.UC_ARM64_REG_PC, pc + 4)
                return
            if tag == "F24" and ins.op_str == "s1e1r, x10":
                require(emu.reg_read(ac.UC_ARM64_REG_X10) == alias + 0x5934000, "wrong disk VA")
                regs["par_el1"] = disk_pa
                emu.reg_write(ac.UC_ARM64_REG_PC, pc + 4)
                return
            if ins.op_str.endswith("x14"):
                require(vm and emu.reg_read(ac.UC_ARM64_REG_X14) == io, "unexpected alias")
            else:
                require(emu.reg_read(ac.UC_ARM64_REG_X9) == RING, "unexpected translation request")
            regs["par_el1"] = result
        elif ins.mnemonic == "msr" and ins.op_str.startswith("par_el1"):
            regs["par_el1"] = emu.reg_read(ac.UC_ARM64_REG_X12)
        elif ins.mnemonic != "tlbi":
            return
        emu.reg_write(ac.UC_ARM64_REG_PC, pc+4)
    for address in (BASE, alias):
        u.hook_add(UC_HOOK_CODE, model, begin=address+PAD, end=address+PAD+0x9ff)

    disk_pa = BASE + 0x5934000
    def one(i):
        site, word, name = sites[i]
        start = BASE if i == 1 and not vm else alias
        stop = start+site+4
        if i >= 3 or vm:
            stop = start+site+(((word & 0x3ffffff) ^ 0x2000000)-0x2000000)*4
        saved = iokit and not cpu and name in PARENT
        if saved:
            sp = u.reg_read(ac.UC_ARM64_REG_SP)
            u.mem_write(sp+STACK_OFFSETS[PARENT[name]], struct.pack("<Q", io))
            u.reg_write(ac.UC_ARM64_REG_X28, 37)
        if tag in ("F17", "F19") and name in ("CLASS!", "NAMES!", "RESRC!", "WNAME!"):
            buf = u.reg_read(ac.UC_ARM64_REG_SP) + 0x70
            if name == "WNAME!":
                u.mem_write(buf, b"Waiting_'Mock_Name-17'\\x00")
                u.reg_write(ac.UC_ARM64_REG_X1, buf)
            else:
                u.mem_write(buf, b"Mock_Name-17\\x00")
                u.reg_write(ac.UC_ARM64_REG_X0, buf)
        if name == "PANICK":
            u.reg_write(ac.UC_ARM64_REG_X6, alias+0x43a98e8)
        if name == "SYNCEX":
            if tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"):
                u.reg_write(ac.UC_ARM64_REG_X1, (0x25 << 26) | 0x12345)
            ctx = alias+0x5917000
            u.reg_write(ac.UC_ARM64_REG_X19, ctx)
            u.mem_write(ctx, struct.pack("<I", 21))
            u.mem_write(ctx+0x108, struct.pack("<QI", alias+0x43a390c, 4))
        keep = [getattr(ac, f"UC_ARM64_REG_X{j}") for j in (*range(9), *range(18, 31))]
        initial = {reg: u.reg_read(reg) for reg in keep}
        initial[ac.UC_ARM64_REG_NZCV] = 0xa0000000
        u.reg_write(ac.UC_ARM64_REG_NZCV, 0xa0000000)
        initial[ac.UC_ARM64_REG_SP] = u.reg_read(ac.UC_ARM64_REG_SP)
        if vm:
            if not cpu and name in ("VMDONE", "KBEGIN", "THREAD"):
                initial[ac.UC_ARM64_REG_X28] = mapped
            if word >> 26 == 0x25:
                initial[ac.UC_ARM64_REG_X30] = start+site+4
        elif i == 1:
            initial[ac.UC_ARM64_REG_X0] = (initial[ac.UC_ARM64_REG_X20]+initial[ac.UC_ARM64_REG_X22]) % 2**64
        elif i == 2:
            initial[ac.UC_ARM64_REG_X19] = initial[ac.UC_ARM64_REG_X0]
        else:
            initial[ac.UC_ARM64_REG_X30] = start+site+4
        u.emu_start(start+site, stop, count=4096 if tag in ("F17", "F19", "F25") else 512)
        require(u.reg_read(ac.UC_ARM64_REG_PC) == stop, "wrong destination "+name)
        require(all(u.reg_read(r) == v for r, v in initial.items()), "register mismatch "+name)

        if saved:
            u.reg_write(ac.UC_ARM64_REG_X28, io)

    if tag in ("F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"):
        u.reg_write(ac.UC_ARM64_REG_X20, 0x1234)
        call = NOTIFY_REGISTER if tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25") else 0x43a8f4c
        u.emu_start(alias+call+8, alias+call+24, count=4)
        require(u.reg_read(ac.UC_ARM64_REG_X0) == 0x1234 and u.reg_read(ac.UC_ARM64_REG_X1) == (0 if tag in ("F18", "F19", "F20", "F24", "F25") else 2),
                "unexpected root service registration arguments")
    before = u.mem_read(RING, 4096)
    for result in (() if boot else (1, RING+4096)):
        one(2)
        require(u.mem_read(RING, 4096) == before, "invalid mapping wrote a record")
    result = RING
    for i in range(0 if boot else 1, len(sites)):
        if vm and (sites[i][2] in ("VMDONE", "KBEGIN") or (iokit and i == 0)):
            require(u.mem_read(alias+0xdf7000, 34*4096) == tables(False), "TTBR transition")
            old = bytes(u.mem_read(RING, 4096))
            u.mem_write(io, old)
            u.mem_unmap(RING, 4096)
            for mapped, result in ((0, RING), (io, RING+4096), (io, 1)):
                one(i)
                require(u.mem_read(io, 4096) == old, "unsafe IO write")
            mapped, result = io, RING
        if boot and sites[i][2] == "THREAD":
            u.reg_write(ac.UC_ARM64_REG_X28, 0)
        if cpu and i:
            u.reg_write(ac.UC_ARM64_REG_X28, 0x100+i)
            require(u.mem_read(alias+ALIAS_CELL, 8) == struct.pack("<Q", io), "shared mapping")
        if tag == "F25" and sites[i][2] in STORAGE_NAMES:
            # Put each terminator at the end of the last mapped page.
            for text in ["", "IOMedi", "IOMediaExtra", "com.apple.iokit.IOStorageFamily2",
                         *(x[0] for x in STORAGE_NAMES[sites[i][2]])]:
                ptr = alias + 0x6000000 - len(text) - 1
                u.mem_write(ptr, text.encode() + b"\0")
                u.reg_write(ac.UC_ARM64_REG_X0, ptr)
                one(i)
            continue
        if tag == "F24" and sites[i][2] == "MDGOOD":
            u.reg_write(ac.UC_ARM64_REG_X20, 4096)
            u.reg_write(ac.UC_ARM64_REG_X21, (alias + 0x5934000) >> 12)
            u.mem_write(alias + 0x5934020, struct.pack("<4sIQ", b"NXSB", 4096, 4096))
            for disk_pa in (1, BASE + 0x5935000, BASE + 0x5934000):
                one(i)
            continue
        one(i)
    content = b"old"+b"".join(f"K70U-{tag}:{name}\n".encode() for _, _, name in sites)
    if tag == "F25":
        for kind, names in STORAGE_NAMES.items():
            records = b"".join(f"K70U-F25:{marker}\n".encode() for _, marker in names)
            content = content.replace(f"K70U-F25:{kind}\n".encode(), records)
    if tag == "F24":
        content = content.replace(b"K70U-F24:MDGOOD\n",
                                  b"K70U-F24:MDGOOD\n"*2 + b"K70U-F24:MDNXSB\n")
    if tag == "F14":
        content = content.replace(b"K70U-F14:PANICK\n", b"K70U14P:43a98e4\n")
        content = content.replace(b"K70U-F14:SYNCEX\n", b"K70U14S:43a390c\n")
    if tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"):
        content = content.replace(f"K70U-{tag}:PANICK\n".encode(), f"K70U{tag[1:]}P:43a98e4\n".encode())
        content = content.replace(f"K70U-{tag}:SYNCEX\n".encode(), f"{tag}:S25:43a390c\n".encode())
    if tag in ("F17", "F19"):
        for name in ("CLASS!", "NAMES!", "RESRC!", "WNAME!"):
            content = content.replace(f"K70U-{tag}:{name}\n".encode(),
                                      f"{name[0]}{tag[1:]}:Mock_Name-17".encode().ljust(31) + b"\n")
    expected = struct.pack("<III", 0x43474244, len(content), len(content))+content
    require(u.mem_read(io if vm else RING, 4096) == expected.ljust(4096, b"\0"), "bad pmsg output")
    require(u.mem_read(alias+0xdf7000, 34*4096) == tables(False), "temporary mapping retained")
    print(f"{tag}: cold tables, mapping failures, {len(sites)} slots and removal passed.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("kernel", "native", "zig"):
        cli.add_argument(arg, type=Path)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--f04", action="store_true")
    mode.add_argument("--f05", action="store_true")
    mode.add_argument("--f06", action="store_true")
    for tag in DT_MODES:
        mode.add_argument("--" + tag.lower(), dest="dt_tag", action="store_const", const=tag)
    a = cli.parse_args()
    opts = dict(dt=bool(a.dt_tag), dt_tag=a.dt_tag or "F07")
    image = trace(a.kernel.read_bytes(), a.native.read_bytes(), a.zig, vm=a.f04, boot=a.f05, io=a.f06, **opts)
    run(image, vm=a.f04, boot=a.f05, iokit=a.f06, **opts)
