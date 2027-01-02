# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Measure nonblack bounds in a confirmed Home interval, including repeated previews.

One captures.tsv row contains device milliseconds, presentation sequence and
the saved sequence whose RGB565 rows [75,1348) matched. This tool accepts the
single-IDAT, unfiltered PNG emitted by usb_debug.png only. Bounds are half-open.
"""
import argparse
from collections import Counter
from pathlib import Path
import struct
import zlib

from usb_debug import WIDTH, HEIGHT

STRIDE = WIDTH * 3 + 1
HEADER = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)


def rows(path):
    if path.stat().st_size > 2 * STRIDE * HEIGHT:
        raise ValueError("oversized preview")
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("invalid PNG signature")
    pos = 8

    def take(tag):
        nonlocal pos
        size = int.from_bytes(data[pos:pos+4], "big")
        end = pos + 8 + size
        if end + 4 > len(data) or data[pos+4:pos+8] != tag:
            raise ValueError("unexpected PNG chunks")
        if zlib.crc32(data[pos+4:end]) != int.from_bytes(data[end:end+4], "big"):
            raise ValueError("corrupt PNG chunk")
        body = data[pos+8:end]
        pos = end + 4
        return body

    if take(b"IHDR") != HEADER:
        raise ValueError("wrong preview format")
    decoder = zlib.decompressobj()
    raw = decoder.decompress(take(b"IDAT"), STRIDE * HEIGHT + 1)
    if (len(raw) != STRIDE * HEIGHT or not decoder.eof or decoder.unused_data or
            any(raw[::STRIDE]) or take(b"IEND") or pos != len(data)):
        raise ValueError("incomplete or unsupported preview")
    return raw


def measure(raw, cx, cy):
    left, right, top, bottom = WIDTH, 0, HEIGHT, 0
    for y in range(cy-34, cy+34):
        start = y * STRIDE + 1
        for x in range(cx-34, cx+34):
            pos = start + x * 3
            if raw[pos:pos+3] != b"\0\0\0":
                left, right = min(left, x), max(right, x+1)
                top, bottom = min(top, y), max(bottom, y+1)
    return (left, right, top, bottom) if right else ()


def audit(folder, home, center):
    first, last = home
    cx, cy = center
    if not 0 < first <= last or not (34 <= cx <= WIDTH-34 and 75+34 <= cy <= 1348-34):
        raise ValueError("range or 68x68 box outside retained pixels")
    saved, cached, counts = set(), {}, Counter()
    prior = ms = 0
    for row in (folder / "captures.tsv").read_text(encoding="ascii").splitlines():
        stamp, seq, ref = map(int, row.split("\t"))
        if stamp < ms or seq <= prior:
            raise ValueError("non-monotone preview sequence")
        prior, ms = seq, stamp
        if seq == ref:
            saved.add(ref)
        if ref != -1 and ref not in saved:
            raise ValueError("unknown preview reference")
        if not first <= seq <= last:
            continue
        if ref == -1:
            raise ValueError("missing preview in selected interval")
        if ref not in cached:
            cached[ref] = measure(rows(folder / f"frame-{ref}.png"), cx, cy)
        counts[seq % 2, cached[ref]] += 1
    if {key[0] for key in counts} != {0, 1}:
        raise ValueError("both parities required")
    return counts, len(cached)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("folder", type=Path)
    cli.add_argument("--home", type=int, nargs=2, metavar=("FIRST", "LAST"), required=True)
    cli.add_argument("--center", type=int, nargs=2, metavar=("X", "Y"), required=True)
    args = cli.parse_args()
    try:
        groups, images = audit(args.folder, args.home, args.center)
        print(f"saved={images} samples={sum(groups.values())}")
        for (parity, box), number in sorted(groups.items()):
            print(f"parity={parity} bounds={box or 'empty'} samples={number}")
    except (OSError, ValueError, zlib.error) as exc:
        cli.error(str(exc))
