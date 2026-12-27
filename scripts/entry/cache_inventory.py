#!/usr/bin/env python3
"""Inventory 24B156 system cache dependencies in a local raw SystemOS APFS volume."""
import argparse
from pathlib import Path
import re
import struct
import subprocess

CACHE = "System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e"
SYSTEM_UUID = "c78313fc73c7461da8a7d3273e1b2b7b"


def requirements(data):
    # Apple dyld_cache_format.h, dyld_cache_header and dyld_subcache_entry.
    if len(data) < 0x200 or data[:16] != b"dyld_v1  arm64e\0":
        raise ValueError("expected an arm64e cache")
    offset, count = struct.unpack_from("<II", data, 0x188)
    if not 0x200 <= offset <= len(data) or not 0 < count <= (len(data)-offset)//56:
        raise ValueError("invalid cache table")
    required = set()
    for i in range(count):
        suffix = data[offset + i*56 + 24:offset + (i+1)*56].split(b"\0", 1)[0].decode("ascii")
        if not re.fullmatch(r"\.[0-9]{2}(\.[a-z0-9]+)?", suffix) or CACHE+suffix in required:
            raise ValueError(f"invalid or duplicate cache suffix {suffix!r}")
        required.add(CACHE + suffix)
    return required


def inventory(seven, path):
    def run(mode, *options):
        result = subprocess.run([seven, mode, "-tAPFS", *options, path,
                                 CACHE + ("*" if mode == "l" else "")],
                                stdout=subprocess.PIPE, check=True)
        return result.stdout

    listing = run("l", "-slt", "-sccUTF-8").decode("utf8").replace("\\", "/")
    if f"vol_uuid: {SYSTEM_UUID}" not in listing.lower():
        raise ValueError("unexpected APFS volume")
    entries = {}
    for name, size in re.findall(r"(?m)^Path = (.+?)\r?\nSize = (\d+)", listing):
        if name in entries:
            raise ValueError(f"duplicate member {name}")
        entries[name] = int(size)
    if not 0 < entries.get(CACHE, 0) <= 16 << 20:
        raise ValueError("no usable main cache")
    header = run("x", "-so")
    if len(header) != entries[CACHE]:
        raise ValueError("incomplete main cache")
    required = requirements(header)
    missing = sorted(name for name in required if not entries.get(name))
    if missing:
        raise ValueError(f"missing or empty cache parts: {missing}")
    print(f"arm64e main {len(header)} bytes, {len(required)} referenced files listed, "
          f"{sum(entries[name] for name in required)} logical bytes in parts")
    print("Other cache entries:", sorted(name[len(CACHE):] for name in entries.keys() - required - {CACHE}))
    if "WARNINGS:" in listing:
        print("7-Zip volume warning:", listing.split("WARNINGS:", 1)[1].strip().splitlines()[0])
    print("Inventory only. No evidence of subcache decompression, authentication or runtime mapping.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("systemos", type=Path)
    parser.add_argument("--seven", default="7z")
    args = parser.parse_args()
    inventory(args.seven, args.systemos)
