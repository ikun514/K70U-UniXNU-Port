# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare two USB previews with sampled full-size RGhA scissors.

Coordinates are half-open. A geometric match does not establish a CB-to-swap
association. Never output pixels, labels, physical addresses or file contents.
"""
import argparse
from collections import Counter
from pathlib import Path
import re
import struct
import zlib

from check_glass_trace import analyze
from usb_debug import WIDTH, HEIGHT


def preview(data):
    """Accept exactly the unfiltered 8-bit RGB subset emitted by usb_debug.png."""
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ValueError("expected USB preview PNG")
    pos = 8
    chunks = {}
    for name in (b"IHDR", b"IDAT", b"IEND"):
        if len(data) < pos + 12 or data[pos+4:pos+8] != name:
            raise ValueError("unexpected PNG layout")
        size = int.from_bytes(data[pos:pos+4], "big")
        end = pos + 8 + size
        if end + 4 > len(data) or zlib.crc32(data[pos+4:end]) != int.from_bytes(data[end:end+4], "big"):
            raise ValueError("truncated or corrupt PNG")
        chunks[name] = data[pos+8:end]
        pos = end + 4
    if (pos != len(data) or chunks[b"IEND"] or
            chunks[b"IHDR"] != struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)):
        raise ValueError("unexpected USB preview format")
    decoder = zlib.decompressobj()
    stride = WIDTH * 3 + 1
    pixels = decoder.decompress(chunks[b"IDAT"], stride * HEIGHT + 1)
    if (not decoder.eof or decoder.unused_data or len(pixels) != stride * HEIGHT
            or any(pixels[::stride])):
        raise ValueError("unexpected size, extra data or PNG filters")
    return [pixels[i+1:i+stride] for i in range(0, len(pixels), stride)]


def compare(trace, first, last):
    analyze(trace)
    a, b = preview(first), preview(last)
    left, top, right, bottom = WIDTH, HEIGHT, 0, 0
    changed = rows = 0
    for y, (old, new) in enumerate(zip(a, b, strict=True)):
        if old == new:
            continue
        xs = [x for x in range(WIDTH) if old[x*3:x*3+3] != new[x*3:x*3+3]]
        changed += len(xs)
        rows += 1
        left, top = min(left, xs[0]), min(top, y)
        right, bottom = max(right, xs[-1]+1), y+1
    if not changed:
        raise ValueError("identical previews")
    hits = Counter()
    for cb, chunk in enumerate(trace.split("=== CB ")[1:], 1):
        display = False
        for line in chunk.splitlines():
            if not line.startswith("  D"):
                display = line.startswith("RP 1220x2712 fmt=4 ios=1 ")
                continue
            if not display:
                continue
            m = re.search(r" sc=1\((\d+),(\d+),(\d+),(\d+)\)", line)
            if not m:
                continue
            x, y, w, h = map(int, m.groups())
            # The preview samples every second pixel, including the origin.
            # Collect partial clips only, matching the exact vertical span
            # and covering every changed horizontal sample.
            if ((x, y, w, h) != (0, 0, 2*WIDTH, 2*HEIGHT) and
                    x+w <= 2*WIDTH and y+h <= 2*HEIGHT and
                    (y+1)//2 == top and (y+h+1)//2 == bottom and
                    x <= 2*left and x+w > 2*(right-1)):
                hits[cb, x, y, w, h] += 1
    return (left, top, right, bottom), rows, changed, hits


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("trace", "first", "last"):
        cli.add_argument(arg, type=Path)
    args = cli.parse_args()
    try:
        bounds, rows, changed, hits = compare(args.trace.read_text(encoding="utf8"),
                                              args.first.read_bytes(), args.last.read_bytes())
    except (ValueError, OSError, zlib.error) as exc:
        cli.error(str(exc))
    print(f"preview_bounds={bounds} changed_rows={rows} changed_pixels={changed} candidates={len(hits)}")
    for (cb, x, y, w, h), count in hits.most_common():
        print(f"cb={cb} scissor={x},{y},{w},{h} sampled_draws={count}")
