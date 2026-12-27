#!/usr/bin/env python3
"""Correlate a previous Linux console with the b17202 entry carrier. No device writes."""
import argparse
from pathlib import Path
import re
import struct
import sys

from pack import (BASE, BANNER, BANNER_TEMPLATE, EXIT, LINUX_PC, PC, START,
                  STUB, XNU, branch, decode, require, stage)


def evidence(body, kernel, console):
    require(body.startswith(b"ANDROID!") and len(body) >= 32014336, "boot v4 body")
    n, = struct.unpack_from("<I", body, 8)
    require(n == 32007866 and body[44:68] == b"k70u.xnu=b17202:pending!", "unexpected build")
    raw = decode(body[4096:4096+n])
    label = BANNER_TEMPLATE.replace(b"000000", b"b17202")
    require(raw[BANNER:BANNER+28] == label and raw.count(label) == 2
            and b"b17202:X:" not in raw, "unexpected static banner")
    stub = STUB - BASE
    for src, dst in ((BASE+4, STUB), (STUB+0x320, XNU+PC),
                     (XNU+PC, XNU+START), (XNU+EXIT, STUB+0x200),
                     (STUB+0x324, LINUX_PC)):
        require(raw[src-BASE:src-BASE+4] == branch(src, dst), "unexpected branch")
    require(raw[stub+0x300:stub+0x31c] == label, "different code placeholder")
    direct = stage(kernel)
    for start, size in ((PC, 4), (START, EXIT-START)):
        pos = XNU-BASE+start
        require(raw[pos:pos+size] == direct[start:start+size], "native instructions differ")
    # Decode the page loaded by ADRP x25 in the actual entry sequence.
    pc = XNU+START+40
    instr, = struct.unpack_from("<I", raw, pc-BASE)
    require(instr & 0x9f00001f == 0x90000019, "expected ADRP x25")
    pages = (((instr >> 5) & 0x7ffff) << 2) | ((instr >> 29) & 3)
    if pages & 0x100000:
        pages -= 0x200000
    page = (pc & ~4095) + (pages << 12)
    rows = [line for line in console.splitlines() if b"Linux version " in line]
    require(len(rows) == 1 and b"Linux version 6.1.162-android14-11-gddab21e1a7ae " in rows[0],
            "missing or ambiguous kernel version")
    match = re.search(rb" SMP PREEMPT K70U-XNU b17202:X:([0-9a-f]{8})\s*$", rows[0])
    require(match, "missing completed b17202 stage")
    value = int(match[1], 16)
    el = value & 3
    require(el in (1, 2) and value == page | el, "unexpected return value")
    require(f"All CPU(s) started at EL{el}".encode() in console, "Linux EL disagrees")
    return f"b17202 X {value:08x}, native entry {XNU+PC:#x}, x25={page:#x}, EL{el}"


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("boot", type=Path)
    cli.add_argument("kernel", type=Path)
    args = cli.parse_args()
    try:
        print(evidence(args.boot.read_bytes(), args.kernel.read_bytes(),
                       sys.stdin.buffer.read(0x40000)))
    except (ValueError, OSError) as error:
        cli.error(str(error))
