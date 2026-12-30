# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only MT6989 CSF firmware section inventory. No extraction or MMIO."""
import argparse
from collections import Counter
from pathlib import Path
import struct
import sys


def inspect(blob):
    if len(blob) < 20:
        raise ValueError("truncated CSF header")
    magic, minor, major, _, _, _, limit = struct.unpack_from("<IBBHIII", blob)
    if magic != 0xc3f13a6e or major or not 20 <= limit <= len(blob) or limit % 4:
        raise ValueError("unsupported CSF image")
    pos = 20
    types = Counter()
    sections = []
    while pos < limit:
        entry, = struct.unpack_from("<I", blob, pos)
        kind, size = entry & 255, (entry >> 8) & 255
        if size < 4 or size % 4 or pos + size > limit:
            raise ValueError(f"invalid CSF record at {pos:#x}")
        types[kind] += 1
        if kind == 0:
            if size < 24:
                raise ValueError("truncated mapping")
            flags, lo, hi, start, end = struct.unpack_from("<5I", blob, pos+4)
            if (lo >= hi or (lo | hi) & 4095 or not start <= end <= len(blob)
                    or end - start > hi - lo or (start != end and start < limit)):
                raise ValueError(f"invalid mapping at {pos:#x}")
            sections.append((lo, hi, flags, end-start))
        elif kind not in (1, 2, 3, 4, 6) and not entry & (1 << 31):
            raise ValueError(f"unknown required CSF record {kind}")
        pos += size
    if not sections:
        raise ValueError("no firmware mappings")
    return major, minor, types, sections


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", help="private mali_csffw.bin or - to read from stdin")
    args = parser.parse_args()
    blob = sys.stdin.buffer.read() if args.file == "-" else Path(args.file).read_bytes()
    major, minor, types, maps = inspect(blob)
    print(f"CSF {major}.{minor} length={len(blob)} records={sum(types.values())} types={dict(types)}")
    modes = ("none", "cached", "uncached-coherent", "cached-coherent")
    counts = Counter()
    for lo, hi, flags, n in maps:
        attr = "".join(c if flags & (1 << i) else "-" for i, c in enumerate("rwx"))
        mode = modes[(flags >> 3) & 3]
        protected = bool(flags & (1 << 5))
        target = "protected" if protected else "shared" if flags & (1 << 30) else "ordinary"
        counts[(target, mode)] += (hi-lo)//4096
        print(f"VA [{lo:#010x},{hi:#010x}) {attr} flags={flags:#010x} data={n} {target} cache={mode}")
    for (target, mode), pages in sorted(counts.items()):
        print(f"{target} cache={mode} pages={pages}")
    print(f"pages={sum((hi-lo)//4096 for lo,hi,_,_ in maps)} shared={sum(bool(f & 1<<30) for _,_,f,_ in maps)}")


if __name__ == "__main__":
    main()
