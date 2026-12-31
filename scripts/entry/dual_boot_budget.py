# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only K70U capacity study. Never creates GPT images or resizes filesystems."""
import argparse
import re
import struct
import zlib

from check_varstore import adb, root

BLOCK = 4096
TOTAL = 129155072
GIB = 1 << 18  # 4 KiB blocks
SEGMENT = 512
# Physical order differs from GPT entry order. Ends are exclusive.
FIXED = {
    1: ("misc", 8, 136),
    91: ("userdata", 2963712, 123907840),
    93: ("unixnu", 123907840, 129150968),
    92: ("flashinfo", 129150968, TOTAL - 8),
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def lab_layout(primary, tail):
    """Identify the exact factory exceptions documented in handover-f27-f34."""
    require(len(primary) == BLOCK * 5 and tail == bytes(8 * BLOCK), "unrecognized GPT regions")
    h = bytearray(primary[:92])
    crc, = struct.unpack_from("<I", h, 16)
    struct.pack_into("<I", h, 16, 0)
    require(crc == zlib.crc32(h), "bad primary GPT header CRC")
    require(struct.unpack_from("<8sIIIIQQQQ16sQII", h) ==
            (b"EFI PART", 65536, 92, 0, 0, 1, TOTAL - 1, 34, TOTAL - 9, bytes(16), 2, 128, 128),
            "unexpected primary geometry")
    table = primary[BLOCK:]
    require(zlib.crc32(table) == struct.unpack_from("<I", h, 88)[0], "bad partition array CRC")
    entries, names, ids = {}, set(), set()
    for i in range(128):
        row = table[128*i:128*(i+1)]
        if row == bytes(128):
            continue
        name = row[56:].decode("utf-16-le").rstrip("\0")
        start, last = struct.unpack_from("<QQ", row, 32)
        guid = bytes(row[16:32])
        require(any(row[:16]) and any(guid) and guid not in ids and
                name and "\0" not in name and name not in names, "invalid or duplicate entry")
        require((start >= 34 or i == 0) and 8 <= start <= last < TOTAL-8, "partition bounds")
        names.add(name)
        ids.add(guid)
        entries[i+1] = name, start, last+1
    require(set(entries) == set(range(1, 94)) and
            all(entries[i] == item for i, item in FIXED.items()), "unexpected lab partitions")
    ordered = sorted(entries.values(), key=lambda item: item[1])
    require(all(a[2] <= b[1] for a, b in zip(ordered, ordered[1:])), "overlapping partitions")


def estimate(superblocks, available, gib):
    """Mirror upstream F2FS units. The APFS marker is outside the Data extent."""
    require(len(superblocks) == 2*BLOCK, "short F2FS read")
    s = superblocks[1024:BLOCK]
    require(s == superblocks[BLOCK+1024:] and struct.unpack_from("<I", s)[0] == 0xf2f52010,
            "inconsistent F2FS copies")
    sector, per, block, segment, section = struct.unpack_from("<5I", s, 8)
    require(9 <= sector <= 12 and sector+per == block == 12 and segment == 9 and section == 1
            and not s[2201] and not (struct.unpack_from("<I", s, 2180)[0] & 2),
            "unsupported F2FS geometry")
    before, = struct.unpack_from("<Q", s, 36)
    _, start, end = FIXED[91]
    require(before == end-start and 0 < available <= before, "unexpected mapped size or free space")
    require(0 < gib <= 256, "expected 1..256 GiB")
    needed = gib*GIB + SEGMENT
    require(needed < available and (before-needed) % SEGMENT == 0, "insufficient F2FS space or alignment")
    return before-needed, end-needed, end-gib*GIB, end


def probe(gib):
    for name, value in (("ro.product.device", "rothko"), ("ro.product.model", "2407FRK8EC"),
                        ("ro.boot.slot_suffix", "_a"), ("sys.boot_completed", "1")):
        require(adb("shell", "getprop", name).strip() == value.encode(), "expected K70U Android A")
    require(root("blockdev --getss /dev/block/sdc").strip() == b"4096" and
            int(root("blockdev --getsize64 /dev/block/sdc")) == TOTAL*BLOCK, "unexpected LU2")
    for i, (name, start, end) in FIXED.items():
        require(root(f"readlink -f /dev/block/by-name/{name}").strip() == f"/dev/block/sdc{i}".encode()
                and int(root(f"cat /sys/class/block/sdc{i}/start")) == 8*start
                and int(root(f"cat /sys/class/block/sdc{i}/size")) == 8*(end-start), "sysfs mismatch")
    lab_layout(root("dd if=/dev/block/sdc bs=4096 skip=1 count=5 2>/dev/null"),
               root(f"dd if=/dev/block/sdc bs=4096 skip={TOTAL-8} count=8 2>/dev/null"))
    rows = [r.split() for r in root("cat /proc/mounts").decode().splitlines() if r.split()[1] == "/data"]
    require(len(rows) == 1 and rows[0][2] == "f2fs" and "checkpoint=disable" not in rows[0][3],
            "expected a single checkpointed F2FS /data")
    device = rows[0][0]
    require(re.fullmatch("/dev/block/dm-[0-9]+", device), "unexpected /data source")
    node = device.split("/")[-1]
    require(root(f"ls /sys/class/block/{node}/slaves").split() == [b"sdc91"] and
            root("ls /sys/class/block/sdc91/holders").split() == [node.encode()] and
            int(root(f"blockdev --getsize64 {device}")) == (FIXED[91][2]-FIXED[91][1])*BLOCK,
            "unexpected mapper")
    size, free = map(int, root("stat -f -c '%S %a' /data").split())
    require(size == BLOCK, "unexpected statfs block size")
    sb = root(f"dd if={device} bs=4096 count=2 2>/dev/null")
    left, marker, first, end = estimate(sb, free, gib)
    print("READ ONLY. Primary GPT and array CRC OK, disk GUID zero, backup area zero, misc at LBA 8.")
    print(f"Android A F2FS available={free/GIB:.3f} GiB projected partition={left/GIB:.6f} GiB")
    print(f"Projected 4 KiB LBA ranges: reserve [{marker},{first}) Data [{first},{end}) {gib} GiB")
    print("Existing unixnu, legacy 2 GiB Data and flashinfo retained in projection.")
    print("Upstream split inapplicable. Recovery resize support and data migration unverified.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-gib", type=int, default=256)
    try:
        probe(parser.parse_args().data_gib)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
