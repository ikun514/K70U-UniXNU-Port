# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only K70U capacity study. Never creates GPT images or resizes filesystems."""
import argparse
import re
import struct
import zlib
from pathlib import Path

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


def _layout(primary, tail, fixed):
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
    require(set(entries) == set(range(1, max(fixed)+1)) and
            all(entries[i] == item for i, item in fixed.items()), "unexpected lab partitions")
    ordered = sorted(entries.values(), key=lambda item: item[1])
    require(all(a[2] <= b[1] for a, b in zip(ordered, ordered[1:])), "overlapping partitions")


def lab_layout(primary, tail):
    _layout(primary, tail, FIXED)


def check_mirror(primary, tail):
    """Match the final 16 KiB array and alternate header to a verified primary."""
    require(len(primary) == 5*BLOCK and len(tail) == 8*BLOCK, "short GPT regions")
    require(tail[:3*BLOCK] == bytes(3*BLOCK) and tail[3*BLOCK:7*BLOCK] == primary[BLOCK:],
            "unexpected GPT gap or backup array")
    header = bytearray(tail[7*BLOCK:])
    crc, = struct.unpack_from("<I", header, 16)
    struct.pack_into("<I", header, 16, 0)
    require(crc == zlib.crc32(header[:92]), "bad backup GPT header CRC")
    require(struct.unpack_from("<QQ", header, 24) == (TOTAL-1, 1) and
            struct.unpack_from("<Q", header, 72) == (TOTAL-5,), "bad backup GPT locations")
    for start, end in ((0, 16), (20, 24), (40, 72), (80, BLOCK)):
        require(header[start:end] == primary[start:end], "backup header differs from primary")


def check_projection(original, proposed, gib, *, mirrored=False):
    """Compare two offline LU2 extracts, each LBA 1..5 plus the last eight blocks.

    This verifies a candidate table, never the state of either filesystem.
    The new entry number and label are a proposal, not a device write policy.
    """
    require(len(original) == len(proposed) == BLOCK * 13, "expected 13 blocks per extract")
    require(type(gib) is int and 1 <= gib <= 256, "expected 1..256 GiB")
    prev, new = original[:5*BLOCK], proposed[:5*BLOCK]
    lab_layout(prev, original[5*BLOCK:])
    label, start, end = FIXED[91]
    split = end - gib*GIB - SEGMENT
    fixed = {**FIXED, 91: (label, start, split), 94: ("unixnu_data", split, end)}
    tail = proposed[5*BLOCK:]
    if mirrored:
        check_mirror(new, tail)
    _layout(new, bytes(8*BLOCK) if mirrored else tail, fixed)

    # The existing array is immutable except for userdata's inclusive last
    # LBA and the previously empty row 94. Check header padding as well.
    last = BLOCK + 90*128 + 40
    extra = BLOCK + 93*128
    for a, b in ((0,16), (20,88), (92,last), (last+8,extra), (extra+128,len(prev))):
        require(prev[a:b] == new[a:b], "unrelated GPT change")
    require(new[extra:extra+16] == prev[extra-128:extra-112] and
            new[extra+48:extra+56] == bytes(8), "unexpected Data type or flags")
    return split, split+SEGMENT, end


def filesystem_header(superblocks, sector_bytes):
    """Check both copies against the independently supplied logical sector size."""
    require(len(superblocks) == 2*BLOCK, "short F2FS read")
    s = superblocks[1024:BLOCK]
    require(s == superblocks[BLOCK+1024:] and struct.unpack_from("<I", s)[0] == 0xf2f52010,
            "inconsistent F2FS copies")
    sector, per, block, segment, section, zone = struct.unpack_from("<6I", s, 8)
    require(sector_bytes in (512, BLOCK) and sector == sector_bytes.bit_length()-1 and
            sector+per == block == 12 and segment == 9 and section == zone == 1
            and not s[2201] and not (struct.unpack_from("<I", s, 2180)[0] & 2),
            "unsupported F2FS geometry or sector size mismatch")
    return s


def check_initial(initial, before):
    require(any(initial[108:124]) and struct.unpack_from("<I", initial, 2180)[0] == 0x1499,
            "unexpected F2FS identity or features")
    # Lab layout. One leading segment, then 584 metadata segments. Safe
    # resize leaves the positions and sizes of all metadata areas intact.
    segments = before//SEGMENT-1
    main = segments-584
    require(struct.unpack_from("<Q13I", initial, 36) ==
            (before, main, segments, 2, 18, 102, 462, main, 512, 512, 1536, 10752, 62976, 299520),
            "unexpected initial F2FS segment layout")
    return segments, main


def check_roundtrip(original, reduced, restored, gib, sector_bytes):
    """Verify a matched trio of offline F2FS header pairs, never filesystem contents."""
    require(type(gib) is int and 1 <= gib <= 256, "expected 1..256 GiB")
    _, start, end = FIXED[91]
    before = end-start
    after = before-gib*GIB-SEGMENT
    initial, small, final = (filesystem_header(raw, sector_bytes)
                             for raw in (original, reduced, restored))
    require(initial == final, "restored superblocks differ")
    segments, main = check_initial(initial, before)
    expected = bytearray(initial)
    removed = (before-after)//SEGMENT
    struct.pack_into("<QII", expected, 36, after, main-removed, segments-removed)
    struct.pack_into("<I", expected, 68, main-removed)
    require(small == expected, "unexpected resized F2FS metadata")
    return before, after


def estimate(superblocks, available, gib):
    """Android LU2 and its mapped userdata both use 4 KiB logical sectors."""
    s = filesystem_header(superblocks, BLOCK)
    before, = struct.unpack_from("<Q", s, 36)
    _, start, end = FIXED[91]
    require(before == end-start and 0 < available <= before, "unexpected mapped size or free space")
    require(0 < gib <= 256, "expected 1..256 GiB")
    needed = gib*GIB + SEGMENT
    require(needed < available and (before-needed) % SEGMENT == 0, "insufficient F2FS space or alignment")
    return before-needed, end-needed, end-gib*GIB, end


def tail_usage(report, total_main, kept_main):
    """Count live F2FS blocks beyond the proposed end from a live procfs sample."""
    require(0 < kept_main < total_main, "unexpected main area")
    lines = report.splitlines()
    require(len(lines) >= 3 and lines[0].split() == [b"format:", b"segment_type|valid_blocks"]
            and lines[1].startswith(b"segment_type("), "unsupported segment_info format")
    index = busy = blocks = 0
    for line in lines[2:]:
        fields = line.split()
        if not fields:
            continue
        require(len(fields) > 1 and fields[0] == str(index).encode(), "non-contiguous segment_info")
        for field in fields[1:]:
            require(re.fullmatch(rb"[0-5]\|[0-9]{1,3}", field), "invalid F2FS segment")
            count = int(field[2:])
            require(count <= SEGMENT and index < total_main, "invalid F2FS valid block count")
            if index >= kept_main and count:
                busy += 1
                blocks += count
            index += 1
    require(index == total_main, "incomplete F2FS segment sample")
    return busy, blocks


def probe(gib, segments=False):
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
            root(f"blockdev --getss {device}").strip() == b"4096" and
            int(root(f"blockdev --getsize64 {device}")) == (FIXED[91][2]-FIXED[91][1])*BLOCK,
            "unexpected mapper")
    size, free = map(int, root("stat -f -c '%S %a' /data").split())
    require(size == BLOCK, "unexpected statfs block size")
    sb = root(f"dd if={device} bs=4096 count=2 2>/dev/null")
    left, marker, first, end = estimate(sb, free, gib)
    before = FIXED[91][2]-FIXED[91][1]
    _, main = check_initial(sb[1024:BLOCK], before)
    print("READ ONLY. Primary GPT and array CRC OK, disk GUID zero, backup area zero, misc at LBA 8.")
    print(f"Android A F2FS available={free/GIB:.3f} GiB projected partition={left/GIB:.6f} GiB")
    print(f"Projected 4 KiB LBA ranges: reserve [{marker},{first}) Data [{first},{end}) {gib} GiB")
    print("Existing unixnu (including its current Data area) and flashinfo retained in projection.")
    if segments:
        kept = main - (before-left)//SEGMENT
        busy, blocks = tail_usage(root(f"cat /proc/fs/f2fs/{node}/segment_info"), main, kept)
        print(f"Live sample of main segments [{kept},{main}): {busy} occupied, "
              f"{blocks} valid blocks ({blocks/256:.2f} MiB).")
        print("A live sample cannot authorize a shrink or partition edit, even when empty.")
    print("Upstream split inapplicable. Recovery resize support and data migration unverified.")


def extracts(names, size):
    data = []
    for name in names:
        path = Path(name)
        require(path.is_file() and path.stat().st_size == size, f"expected {size}-byte file")
        data.append(path.read_bytes())
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-gib", type=int, default=256)
    parser.add_argument("--mirrored", action="store_true",
                        help="require a complete backup GPT in the proposed extract")
    parser.add_argument("--segments", action="store_true", help="also sample live F2FS tail occupancy")
    offline = parser.add_mutually_exclusive_group()
    offline.add_argument("--check-roundtrip", nargs=3, metavar=("ORIGINAL", "REDUCED", "RESTORED"),
                         help="offline only, first 8192 bytes of each F2FS image")
    parser.add_argument("--sector-bytes", type=int, choices=(512, BLOCK),
                        help="known logical sector size, required for --check-roundtrip")
    offline.add_argument("--compare-tables", nargs=2, metavar=("ORIGINAL", "PROPOSED"),
                         help="offline only, two 13-block LU2 extracts, no ADB")
    try:
        args = parser.parse_args()
        if args.mirrored and not args.compare_tables:
            parser.error("--mirrored requires --compare-tables")
        if args.segments and (args.check_roundtrip or args.compare_tables):
            parser.error("--segments is only for live Android probes")
        if args.check_roundtrip:
            require(args.sector_bytes is not None, "specify --sector-bytes independently")
            images = extracts(args.check_roundtrip, 2*BLOCK)
            old, new = check_roundtrip(*images, args.data_gib, args.sector_bytes)
            print(f"Offline F2FS headers OK, {args.sector_bytes}-byte sectors, "
                  f"{old} -> {new} -> {old} blocks of 4096 bytes.")
            print("File contents, encryption and device recovery are outside this check.")
        elif args.sector_bytes is not None:
            parser.error("--sector-bytes only applies to --check-roundtrip")
        elif args.compare_tables:
            data = extracts(args.compare_tables, 13*BLOCK)
            marker, first, end = check_projection(*data, args.data_gib, mirrored=args.mirrored)
            print(f"Offline GPT delta OK, marker {marker}, Data [{first},{end}).")
            print("Filesystem shrink, APFS migration and rollback remain unverified.")
        else:
            probe(args.data_gib, args.segments)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
