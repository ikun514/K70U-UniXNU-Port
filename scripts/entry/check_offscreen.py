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
    parser.add_argument("--png", type=Path)
    parser.add_argument("--scale", type=int, choices=(1, 8, 16, 32), default=1)
    args = parser.parse_args()
    try:
        rgb = readback(args.pmsg.read_bytes())
        if args.png:
            with args.png.open("xb") as out:
                out.write(png(rgb, args.scale))
        print("G720 16x12 BGRA8 verified, 192 pixels, 24 guards, extract=2480, sync=1")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
