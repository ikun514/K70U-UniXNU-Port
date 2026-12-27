#!/usr/bin/env python3
"""Locate a K70U FAT32 test volume inside a simulated v4 initrd, without device I/O."""
import argparse
import io
from pathlib import Path
import struct
import tomllib

from pyfatfs.PyFatFS import PyFatBytesIOFS

MIB = 1024 * 1024
LIMIT = 113 * MIB


def ramdisk(path, vendor):
    with path.open("rb") as source:
        head = source.read(4096)
        if vendor:
            if head[:8] != b"VNDRBOOT" or struct.unpack_from("<II", head, 8) != (4, 4096):
                raise ValueError("Expected K70U vendor_boot v4")
            size, = struct.unpack_from("<I", head, 24)
            if struct.unpack_from("<I", head, 2096)[0] != 2128:
                raise ValueError("Unexpected vendor header")
        else:
            if head[:8] != b"ANDROID!" or struct.unpack_from("<I", head, 40)[0] != 4:
                raise ValueError("Expected init_boot v4")
            size, = struct.unpack_from("<I", head, 12)
        if not 0 < size < (64 if vendor else 8)*MIB:
            raise ValueError("Invalid ramdisk length")
        content = source.read(size)
        if len(content) != size:
            raise ValueError("Truncated ramdisk")
        return content


def locate(data):
    """Return exactly one plausible test volume. A FAT backup sector also has a BPB."""
    if len(data) > LIMIT:
        raise ValueError("Outside historical initrd envelope")
    found = []
    start = 0
    while True:
        tag = data.find(b"K70UTEST   FAT32   ", start)
        if tag < 0:
            break
        start = tag + 1
        off = tag - 71
        if off < 0 or off + 512 > len(data) or data[off+510:off+512] != b"\x55\xaa":
            continue
        bps, spc, reserved, fats, roots, short_size = struct.unpack_from("<HBHBHH", data, off+11)
        total, fat = struct.unpack_from("<II", data, off+32)
        root, = struct.unpack_from("<I", data, off+44)
        if (bps != 512 or spc not in (1, 2, 4, 8, 16, 32, 64, 128) or not reserved
                or fats != 2 or roots or short_size or not fat or off + total*bps > len(data)):
            continue
        first = reserved + fats*fat
        count = (total - first) // spc
        if count < 65525 or (count+2)*4 > fat*bps or not 2 <= root < count+2:
            continue
        root_pos = off + (first + (root-2)*spc)*bps
        # Require the top-level EFI directory inside the first root cluster.
        if any(data[i:i+11] == b"EFI        " and data[i+11] & 0x10
               for i in range(root_pos, root_pos + spc*bps, 32)):
            found.append((off, total*bps))
    if len(found) != 1:
        raise ValueError(f"Expected one test volume, found {len(found)}")
    return found[0]


def inspect(images, fixture):
    if not fixture.name.endswith(".test.fat") or fixture.stat().st_size > LIMIT:
        raise ValueError("Use a local *.test.fat")
    prefix = ramdisk(images / "vendor_boot.img", True)
    suffix = ramdisk(images / "init_boot.img", False)
    volume = fixture.read_bytes()
    # No on-disk copy of either vendor input. The loader is not given the offset.
    data = prefix + volume + suffix
    off, length = locate(data)
    if (off, length) != (len(prefix), len(volume)):
        raise ValueError("Selected the wrong FAT slice")
    with PyFatBytesIOFS(io.BytesIO(data[off:off+length])) as fs:
        base = "/EFI/UniXNU/"
        config = tomllib.loads(fs.readbytes(base + "unixnu.toml").decode())
        entry, = config["entry"]
        if entry["path"] != "Payloads/kernel.macho" or entry["id"] != config["boot"]["default"]:
            raise ValueError("Unexpected boot menu")
        with fs.openbin(base + entry["path"]) as kernel:
            head = struct.unpack("<4I", kernel.read(16))
        if head[:2] != (0xfeedfacf, 0x100000c) or head[2] & 255 != 2 or head[3] != 2:
            raise ValueError("Unexpected kernel header")
        adt = fs.readbytes(base + entry["path"] + ".adt")
        if b"iPhone18,2\0" not in adt or b"root-matching\0" in adt:
            raise ValueError("Unexpected test ADT")
    print(f"Simulated initrd: {len(data)} bytes, FAT32 offset={off}, length={length}, "
          f"offset mod 512={off % 512}. Menu, arm64e header and iPhone ADT found.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("images", type=Path)
    cli.add_argument("fixture", type=Path)
    args = cli.parse_args()
    inspect(args.images, args.fixture)
