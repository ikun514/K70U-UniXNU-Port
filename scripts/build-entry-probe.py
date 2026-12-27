#!/usr/bin/env python3
"""Pack the reviewed, RAM-only, 15-second reset probe. No device I/O."""
import argparse
import gzip
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[1]
PAGE = 4096


def build(raw):
    # Check the Image layout, 15-second delay and reset sequence. Use only
    # the reviewed upstream source. This cannot authenticate arbitrary code.
    if (len(raw) != PAGE or raw[56:60] != b"ARM\x64"
            or struct.unpack_from("<3Q", raw, 8) != (0, PAGE, 10)
            or struct.unpack_from("<4I", raw, 64) !=
            (0xd5384248, 0xd53be004, 0xb4000204, 0xd28001e5)
            or struct.unpack_from("<2I", raw, 132) != (0xd4000003, 0x14000000)):
        raise ValueError("Unexpected entry probe binary")
    kernel = gzip.compress(raw, compresslevel=9, mtime=0)
    # Normalize gzip OS byte across zlib versions.
    kernel = kernel[:9] + b"\xff" + kernel[10:]
    header = struct.pack("<8s4I4II1536sI", b"ANDROID!", len(kernel), 0, 0, 1584,
                         0, 0, 0, 0, 4, b"", 0)
    if len(header) != 1584 or len(kernel) > PAGE or gzip.decompress(kernel) != raw:
        raise ValueError("Bad v4 header or kernel")
    return header.ljust(PAGE, b"\0") + kernel.ljust(PAGE, b"\0")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path, help="New *.ram-only.img file outside this repository")
    args = parser.parse_args()
    if args.output.resolve().is_relative_to(ROOT) or not args.output.name.endswith(".ram-only.img"):
        parser.error("Use a new *.ram-only.img path outside this repository")
    try:
        image = build(args.binary.read_bytes())
        with args.output.open("xb") as stream:
            stream.write(image)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    print("RAM ONLY. Never flash. Automatic reset after 15 seconds.")
