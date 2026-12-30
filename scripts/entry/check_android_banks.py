# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check K70U candidate banks against the running Android A view, read-only."""
import argparse
from pathlib import Path
import re
import struct
import sys

from check_memory_window import GAP, RESUME
from check_varstore import adb, root
from window_profiles import PROFILES


def require(ok, error):
    if not ok:
        raise ValueError(error)


def child(parent, name):
    found = [c for c in parent.children if c.name == name]
    require(len(found) == 1, "missing or repeated board node")
    return found[0]


def validate(tree, iomem, profile):
    banks = [(profile.floor, GAP), (RESUME, profile.limit)]

    def clear(lo, end):
        return all(end <= a or lo >= b for a, b in banks)

    mem = child(tree, "memory@40000000").properties
    pools = child(tree, "reserved-memory")
    for node in (tree, pools):
        for key in ("#address-cells", "#size-cells"):
            require(node.properties.get(key) == struct.pack(">I", 2), "unexpected FDT cell count")
    require(pools.properties.get("ranges") == b"", "reserved-memory translates addresses")
    require(mem.get("reg") == struct.pack(">QQ", 0x40000000, 12 << 30), "expected 12 GiB board")
    data = mem.get("mblock_info", b"")
    require(len(data) == 22552, "unexpected LK mblock layout")
    count, = struct.unpack_from("<Q", data)
    require(0 < count <= 128, "unexpected LK mblock count")
    last = covered = 0
    for i in range(count):
        lo, size, rank = struct.unpack_from("<QQQ", data, 8 + 24*i)
        require(last <= lo < lo+size < 1 << 64, "unsorted or invalid mblock")
        last = lo+size
        if covered < 2 and rank == covered and lo <= banks[covered][0] and last >= banks[covered][1]:
            covered += 1
    require(covered == 2, "LK free ranks do not cover both banks")
    dramc = False
    dynamic = 0
    for node in pools.children:
        props = node.properties
        dynamic += "reg" not in props
        addr = props.get("reg", props.get("alloc-ranges", b""))
        require(len(addr) == 16, "unknown reservation extent")
        lo, size = struct.unpack(">QQ", addr)
        require(lo+size < 1 << 64 and clear(lo, lo+size), "FDT reservation overlaps a bank or wraps")
        dramc |= (lo, size) == (0x1bfffe000, 0x2000)
    require(dramc, "DRAMC reservation missing")

    ram = []
    for line in iomem.splitlines():
        if not line.strip():
            continue
        m = re.fullmatch(r"\s*([0-9a-fA-F]+)-([0-9a-fA-F]+)\s*:\s*(.*)", line)
        require(m, "unrecognized iomem line")
        lo, end = int(m[1], 16), int(m[2], 16)+1
        require(lo < end <= 1 << 64, "invalid iomem extent")
        if m[3].strip() == "System RAM":
            ram.append((lo, end))
        else:
            require(clear(lo, end), "iomem reservation overlaps a bank")
    for a, b in banks:
        require(any(lo <= a and b <= end for lo, end in ram), "incomplete System RAM coverage")
    return count, len(pools.children), dynamic


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("core", type=Path, help="trusted UniXNU checkout")
    cli.add_argument("--window-mib", type=int, choices=PROFILES, required=True)
    args = cli.parse_args()
    sys.path.insert(0, str(args.core / "scripts"))
    from unixnu.devicetree import read_fdt
    for key, expected in (("ro.product.device", b"rothko"), ("ro.product.model", b"2407FRK8EC"),
                          ("ro.boot.slot_suffix", b"_a"), ("sys.boot_completed", b"1")):
        require(adb("shell", "getprop", key).strip() == expected, "expected K70U on Android A")
    blob = root("cat /sys/firmware/fdt")
    tree = read_fdt(blob)
    offset, = struct.unpack_from(">I", blob, 16)
    require(offset >= 40 and offset % 8 == 0 and blob[offset:offset+16] == bytes(16),
            "missing or nonempty FDT reserve map")
    profile = PROFILES[args.window_mib]
    count, total, dynamic = validate(tree, root("cat /proc/iomem").decode(), profile)
    print(f"FD {profile.fd} Android A preflight passed: {count} mblocks, {total} reservations, "
          f"{dynamic} dynamic. GCD and final EFI exclusions still require a device run.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, struct.error) as exc:
        sys.exit(str(exc))
