# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read only the F46al marker and APFS checkpoint descriptors on Android A."""
import argparse
import struct
import subprocess
import sys
from uuid import UUID

SIZE = 4096
BLOCKS = 2048 * 256
FIRST = 17409 * 256
UUID_BYTES = UUID("7ad6bd15-57cf-4a67-8800-8386fe888123").bytes
MARKER = b"K70U-VAR-1/17409/2048/24B156".ljust(SIZE, b"\0")


def valid(page):
    if len(page) != SIZE:
        return False
    a = b = 0
    mod = (1 << 32) - 1
    for word, in struct.iter_unpack("<I", page[8:]):
        a = (a + word) % mod
        b = (b + a) % mod
    lo = mod - (a+b) % mod
    hi = mod - (a+lo) % mod
    return struct.unpack_from("<II", page) == (lo, hi)


def superblock(page):
    return (valid(page) and page[72:88] == UUID_BYTES and
            struct.unpack_from("<4sIQ", page, 32) == (b"NXSB", SIZE, BLOCKS))


def inspect(read):
    if read(FIRST-256, 1) != MARKER:
        raise ValueError("missing or foreign varstore marker")
    nx = read(FIRST, 1)
    if not superblock(nx):
        raise ValueError("unexpected APFS container or checksum")
    count, _, base = struct.unpack_from("<IIQ", nx, 104)
    if not 0 < count <= 4096 or not 0 < base <= BLOCKS - count:
        raise ValueError("unexpected APFS checkpoint extent")
    data = read(FIRST+base, count)
    if len(data) != count * SIZE:
        raise ValueError("short checkpoint extent")
    xids = []
    for i in range(count):
        page = data[i*SIZE:(i+1)*SIZE]
        if page[32:36] == b"NXSB" and superblock(page):
            xids.append(struct.unpack_from("<Q", page, 16)[0])
    if not xids:
        raise ValueError("no valid checkpoint superblock")
    return len(xids), max(xids)


def adb(*args):
    p = subprocess.run(["adb", *args], capture_output=True, timeout=45)
    if p.returncode:
        raise OSError("ADB read failed, check the Android A lab target")
    return p.stdout


def root(cmd):
    return adb("exec-out", "su", "-c", cmd)


def read(block, count):
    if not ((block == FIRST-256 and count == 1) or
            (FIRST <= block and 1 <= count <= 4096 and block+count <= FIRST+BLOCKS)):
        raise ValueError("outside the reserved varstore")
    page = root(f"dd if=/dev/block/sdc93 bs={SIZE} skip={block} count={count} 2>/dev/null")
    if len(page) != count * SIZE:
        raise OSError("short APFS metadata read")
    return page


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--after", type=int, help="require a newer checkpoint than this xid")
    args = parser.parse_args()
    for name, want in (("ro.product.device", b"rothko"), ("ro.product.model", b"2407FRK8EC"),
                       ("ro.boot.slot_suffix", b"_a"), ("sys.boot_completed", b"1")):
        if adb("shell", "getprop", name).strip() != want:
            raise ValueError("expected the K70U lab phone on Android A")
    if (root("readlink -f /dev/block/by-name/unixnu").strip() != b"/dev/block/sdc93" or
            root("blockdev --getsize64 /dev/block/sdc93").strip() != b"21475852288" or
            root("cat /sys/class/block/sdc93/start").strip() != b"991262720"):
        raise ValueError("unexpected lab disk layout")
    count, xid = inspect(read)
    print(f"varstore marker, NXSB and UUID OK, valid checkpoints={count} newest_xid={xid}")
    if args.after is not None and xid <= args.after:
        raise ValueError("checkpoint did not advance")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.TimeoutExpired) as exc:
        sys.exit(str(exc))
