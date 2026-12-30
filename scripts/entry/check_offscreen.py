# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate a single G720 gradient capture and export only its observed pixels."""
import argparse
from pathlib import Path
import struct
import zlib

from boot_trace import START, decode


def readback(raw):
    if len(START.findall(raw)) != 1:
        raise ValueError("expected one boot")
    image = bytearray()
    order = ["RESET", "GQUEUE", "GRESULT"] + ["GPIXEL"] * 48
    for line in decode(raw):
        tag, _, rest = line.partition(" ")
        if tag not in ("RESET", "GQUEUE", "GRESULT", "GPIXEL"):
            continue
        if not order or order.pop(0) != tag:
            raise ValueError("duplicate or out-of-order GPU records")
        row = dict(s.split("=") for s in rest.split())
        if tag == "RESET":
            if row["crc"] != "ok" or row["trailing"] != "0":
                raise ValueError("incomplete boot trace")
            continue
        if tag == "GQUEUE":
            if row != dict(extract="2480", terminated="1", phase="6"):
                raise ValueError("queue or termination failed")
        elif tag == "GRESULT":
            if row != dict(marker=str(0x4b37305543534631), sync="1", guards="4095"):
                raise ValueError("store, sync or row guards failed")
        else:
            if int(row["pair"]) != len(image)//6:
                raise ValueError("wrong pair index")
            for name in ("first", "second"):
                for b, g, r, a in struct.iter_unpack("4B", int(row[name]).to_bytes(8, "little")):
                    y, x = divmod(len(image)//3, 16)
                    if (r, g, b, a) != (16*x, 20*y, 240-16*y, 255):
                        raise ValueError(f"mismatch at ({x},{y})")
                    image.extend((r, g, b))
    if order:
        raise ValueError("incomplete GPU capture")
    return bytes(image)


def compare_buffer(rgb, data):
    """Compare the completed 960-byte Metal buffer with observed CSF pixels."""
    if len(data) != 12*80 or len(rgb) != 12*16*3:
        raise ValueError("unexpected gradient buffer extent")
    guard = struct.pack("<Q", 0x5a96c33c6996a55a)
    for y in range(12):
        row = data[y*80:(y+1)*80]
        if row[:8] != guard or row[-8:] != guard:
            raise ValueError(f"damaged guard on row {y}")
        for x, (b, g, r, a) in enumerate(struct.iter_unpack("4B", row[8:-8])):
            i = (y*16+x)*3
            if a != 255 or rgb[i:i+3] != bytes((r, g, b)):
                raise ValueError(f"candidate mismatch at ({x},{y})")


def check_power(raw, expected):
    """Check a sealed F46bw or later capture after readback(raw)."""
    events = []
    for line in decode(raw):
        name, _, rest = line.partition(" ")
        if name not in ("GREF", "GRESET", "GASEND", "GQUIET", "GQUEUE"):
            continue
        row = tuple(int(item.split("=")[1], 0) for item in rest.split())
        events.append((name, row))

    # The first three samples include two asynchronous requests. Only
    # require the count for a given transition after its acknowledgement.
    def take(name):
        if not events or events[0][0] != name:
            raise ValueError(f"missing or out-of-order {name}")
        return events.pop(0)[1]

    def refs(step, power, active):
        observed, p, a = take("GREF")
        if (observed != step or p not in (0, 1) or a not in (0, 1) or a > p or
                (power is not None and p != power) or (active is not None and a != active)):
            raise ValueError(f"unexpected references at step {step}")

    refs(31, None, 0)
    refs(38, 1, None)
    refs(39, 1, 1)
    take("GQUEUE")
    if (take("GRESET") != (0x100, 0, 0) or take("GASEND") != (1, 0, 0) or
            take("GQUIET") != (63, 7, 0)):
        raise ValueError("incomplete reset, AS0 restoration or MCU shutdown")
    if expected == "held":
        refs(48, 1, 1)
    elif expected == "released":
        refs(40, 1, 1)
        refs(41, 1, None)
        refs(32, 1, 0)
        refs(33, None, 0)
        refs(34, 0, 0)
    else:
        raise ValueError("unknown power expectation")
    if events:
        raise ValueError("extra GPU transitions")


def png(rgb, scale):
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind+data)))
    header = struct.pack(">2I5B", 16*scale, 12*scale, 8, 2, 0, 0, 0)
    rows = bytearray()
    for i in range(0, len(rgb), 48):
        row = b"".join(rgb[p:p+3]*scale for p in range(i, i+48, 3))
        rows.extend((b"\0"+row)*scale)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("--power", choices=("held", "released"), help="also check F46bw reset and GPUEB counts")
    parser.add_argument("--compare-bgra", type=Path, help="completed 12-row buffer with both guards")
    parser.add_argument("--png", type=Path)
    parser.add_argument("--scale", type=int, choices=(1, 8, 16, 32), default=1)
    args = parser.parse_args()
    try:
        raw = args.pmsg.read_bytes()
        rgb = readback(raw)
        if args.power:
            check_power(raw, args.power)
            print("GPU reset, AS0 and MCU verified, GPUEB references", args.power)
        if args.compare_bgra:
            if args.compare_bgra.stat().st_size != 960:
                raise ValueError("expected a 960-byte buffer")
            compare_buffer(rgb, args.compare_bgra.read_bytes())
            print("Candidate matches all observed pixels and guards")
        if args.png:
            with args.png.open("xb") as out:
                out.write(png(rgb, args.scale))
        print("G720 16x12 BGRA8 verified, 192 pixels, 24 guards, extract=2480, sync=1")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
