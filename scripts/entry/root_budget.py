#!/usr/bin/env python3
"""Calculate the VerifiedRoot storage budget from a K70U SHNGROOT v1 header.

Takes exactly the first 4096 bytes of unixnu on stdin. This is a geometry
estimate, not policy validation, free-space discovery or a partition writer.
"""
import struct
import sys

BLOCK = 4096
MIB = 1024**2
PART_BYTES = (129150968 - 123907840) * BLOCK
WINDOWS = {"OS": (MIB, 10090*MIB), "SystemOS": (10091*MIB, 6030*MIB)}


def budget(header):
    if len(header) != BLOCK:
        raise ValueError("expected one manifest block")
    magic, version, count, end = struct.unpack_from("<8sIIQ", header)
    if (magic, version, count) != (b"SHNGROOT", 1, 2) or end > PART_BYTES or end % BLOCK:
        raise ValueError("unexpected K70U root layout")
    found = {}
    for i in range(count):
        name, start, length, sector, flags = struct.unpack_from("<32sQQII", header, 24 + i*128)
        label = name.rstrip(b"\0").decode("ascii")
        if (label in found or WINDOWS.get(label) != (start, length) or
                start + length > end or (sector, flags) != (512, 1)):
            raise ValueError("unexpected 24B156 window")
        found[label] = length // BLOCK * 32
    # UniXNU scripts/build-sheng-source-storage.py VROOTB01 directory plus
    # two 544-byte headers. Block tables can be transported separately.
    compact = 32 + (16 + 544) * count
    return found, compact, PART_BYTES - end


if __name__ == "__main__":
    tables, headers, tail = budget(sys.stdin.buffer.read(BLOCK + 1))
    for name, size in tables.items():
        print(f"{name} table bytes {size}")
    print(f"VROOTB01 headers only {headers}, with tables {headers + sum(tables.values())}")
    print(f"Bytes beyond declared image {tail} (occupancy unknown)")
