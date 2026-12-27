#!/usr/bin/env python3
"""Compare a live K70U FDT from stdin to the active firmware memory map."""
import argparse
from pathlib import Path
import re
import struct
import sys


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def ranges(node):
    cells = node.cells("reg")
    require(len(cells) % 4 == 0, "invalid address/size cells")
    for i in range(0, len(cells), 4):
        base = (cells[i] << 32) + cells[i+1]
        size = (cells[i+2] << 32) + cells[i+3]
        require(size and base + size <= 1 << 64, "invalid physical region")
        yield base, base + size


def audit(blob, source, read_fdt):
    tree = read_fdt(blob)
    chosen, = [n for n in tree.children if n.name == "chosen"]
    reserved, = [n for n in tree.children if n.name == "reserved-memory"]
    for n in (tree, reserved):
        require(n.cells("#address-cells") == n.cells("#size-cells") == [2], "unexpected cells")
    dram = [r for n in tree.children if n.name.split("@")[0] == "memory" for r in ranges(n)]
    require(dram == [(0x40000000, 0x340000000)], "expected the 12 GiB K70U")
    blocked = [(a, b, n.name) for n in reserved.children for a, b in ranges(n)]
    require(blocked, "missing fixed reservations")
    fixed = len(blocked)
    off, = struct.unpack_from(">I", blob, 16)
    while True:
        a, size = struct.unpack_from(">QQ", blob, off)
        if not size:
            break
        blocked.append((a, a+size, "memreserve"))
        off += 16

    def value(key):
        raw = chosen.properties[key]
        require(len(raw) in (4, 8), f"invalid {key}")
        return int.from_bytes(raw, "big")

    initrd = value("linux,initrd-start"), value("linux,initrd-end")
    fb = value("atag,videolfb-fb_base_h") << 32 | value("atag,videolfb-fb_base_l")
    display = fb, fb + value("atag,videolfb-vramSize")
    require(any((a, b) == display and k.endswith("-framebuffer") for a, b, k in blocked),
            "framebuffer not reserved")
    desc = {}
    writable = []
    for line in source.splitlines():
        if not line.lstrip().startswith('{"') or "AddMem" not in line:
            continue
        m = re.match(r'\s*\{"([^"]+)",\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+),', line)
        require(m, "unsupported memory descriptor")
        name, address, size = m.groups()
        a = int(address, 16)
        b = a + int(size, 16)
        require(name not in desc and a < b and not (a | b) % 4096, name)
        require(any(x <= a < b <= y for x, y in dram), f"{name} outside DRAM")
        require(all(b <= x or y <= a for x, y in desc.values()), f"{name} descriptor overlap")
        desc[name] = a, b
        if "SYS_MEM," in line:
            writable.append((a, b, name))
        else:
            require("MEM_RES," in line, f"unknown type for {name}")
    require(desc["Display Reserved"] == display, "display disagreement")
    low, high = desc["Incoming Initrd"]
    require(low <= initrd[0] < initrd[1] <= high, "initrd outside envelope")
    require(desc["LK DTB"][1] - desc["LK DTB"][0] >= len(blob), "DTB too large")
    require({"UEFI FD", "UEFI Stack", "DXE Heap", "BootShim Source"} <=
            {name for a, b, name in writable}, "missing bootstrap region")
    errors = []
    for a, b, name in writable:
        for x, y, owner in blocked:
            if x < b and a < y:
                errors.append(f"{name} intersects {owner} [{max(x,a):#x}, {min(y,b):#x})")
    print(f"{fixed} fixed regions, {len(blocked)-fixed} memreserve, {len(writable)} system ranges")
    print(f"initrd [{initrd[0]:#x}, {initrd[1]:#x}), framebuffer [{fb:#x}, {display[1]:#x})")
    require(not errors, "\n".join(errors))
    print("No fixed reservation overlaps. Dynamic allocations and future handoffs remain untested.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("core", type=Path)
    parser.add_argument("memory_map", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.core / "scripts"))
    from unixnu.devicetree import read_fdt
    data = sys.stdin.buffer.read(0x400001)
    require(40 <= len(data) <= 0x400000 and struct.unpack_from(">I", data, 4)[0] == len(data),
            "invalid live FDT length")
    audit(data, args.memory_map.read_text(encoding="utf8"), read_fdt)
