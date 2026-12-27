#!/usr/bin/env python3
"""Correlate the previous Linux console with the K70U entry carrier. No device writes."""
import argparse
from pathlib import Path
import re
import struct
import sys

from pack import (BASE, BANNER, BANNER_TEMPLATE, EXIT, LINUX_PC, PC, START,
                  STUB, VM, XNU, TABLE_EXIT, TRANSLATE_EXIT, FRAME_EXIT, PLATFORM_EXIT,
                  CLOCK_EXIT, branch, decode, require, stage)


def table_evidence(body, kernel, console):
    from table_probe import expected_tables, exit_point, payload
    raw, label = payload(body, kernel)
    tag = label[9:15]
    n, = struct.unpack_from("<I", body, 8)
    stop = exit_point(raw)
    if stop == CLOCK_EXIT:
        require(tag == b"b1720b" and n == 32011044, "clock carrier")
        require(struct.unpack_from("<I", raw, STUB-BASE+0x758)[0] == 0x52800966,
                "clock completion marker")
        stage_code = b"K"
        value = (8 << 24) | (2 << 16) | 13
    elif stop == PLATFORM_EXIT and tag in (b"b17208", b"b17209", b"b1720a"):
        activity = tag == b"b1720a"
        refresh = tag != b"b17208"
        require(n == {b"b17208": 32013767, b"b17209": 32015598, b"b1720a": 32015788}[tag]
                and raw[STUB-BASE+0x330:STUB-BASE+0x334] == b"LOG1",
                "different display carrier")
        require(struct.unpack_from("<6Q", raw, STUB-BASE+4096+40) ==
                (0xfd91f000, 1, 4992, 1220, 2712, 32), "video settings")
        freq = 0x3bd0620 if refresh else 0x3bd04b8
        require(struct.unpack_from("<I", raw, freq)[0] ==
                (0xd53be009 if activity else 0xd53be00a), "display helper")
        pic = raw[0x3be0000:0x3be4000]
        require(pic.count(0) == 10623, "different picture")
        stage_code = b"L"
        value = 2*(len(pic)-pic.count(0))
        if refresh:
            results = re.findall(rb"K70U-XNU " + tag + rb":L:([0-9a-f]{8})", console)
            require(len(results) == 1, "missing refresh result")
            v = int(results[0], 16)
            if activity:
                require(v >> 24 in (0xa6, 0xae), "no new DSI BUSY rise and fall")
            else:
                require(v >> 28 == 8 and (v >> 24 & 15) < 10, "invalid display group")
            require(v >> 20 & 2
                    and v >> 20 & 12 and 1 <= (v >> 16 & 15) <= 3
                    and (v & 65535) == value, "unconfirmed display request")
            value = v
    elif stop == PLATFORM_EXIT:
        require(tag == b"b17207" and n == 32010997, "different platform carrier")
        require(struct.unpack_from("<2I", raw, STUB-BASE+0x740) ==
                (0xaa0b0129, 0x52800a06), "platform marker")
        stage_code = b"P"
        value = struct.unpack_from("<Q", raw, STUB-BASE+4096+96)[0] | 1
    elif stop == FRAME_EXIT:
        require(tag == b"b17206" and n == 32009435, "different arm_init carrier")
        for off, word in ((0x700, 0xd4000001 | (0x7206 << 5)), (0x800, 0xd538520d),
                          (0x834, 0xd69f03e0)):
            require(struct.unpack_from("<I", raw, STUB-BASE+off)[0] == word,
                    "native SVC, syndrome read or ERET")
        stage_code = b"N"
        value = (VM - (XNU-STUB) + 0xe54000 - 16) | 1
    elif stop == TRANSLATE_EXIT and tag == b"b17205":
        require(n == 32009651 and raw[STUB-BASE+0x330:STUB-BASE+0x334] == b"SVC1",
                "different vector carrier")
        require(struct.unpack_from("<I", raw, STUB-BASE+0xa00)[0] ==
                struct.unpack("<I", branch(STUB+0xa00, STUB+0x700))[0], "EL1h vector")
        require(struct.unpack_from("<I", raw, STUB-BASE+0x700)[0] == 0xd538520d
                and struct.unpack_from("<I", raw, STUB-BASE+0x73c)[0] == 0xd69f03e0,
                "syndrome read or ERET")
        svc, = struct.unpack_from("<I", raw, STUB-BASE+0x69c)
        require((svc & 0xffe0001f) == 0xd4000001, "SVC opcode")
        stage_code = b"S"
        value = (0x15 << 26) | (1 << 25) | ((svc >> 5) & 0xffff)
    elif stop == TRANSLATE_EXIT:
        require(tag == b"b17204" and n == 32009554, "different translation carrier")
        require(struct.unpack_from("<4I", raw, STUB-BASE+0x500) ==
                (0xd5033f9f, 0xd518100a, 0xd5033fdf, 0xd61f01c0), "MMU branch")
        require(struct.unpack_from("<5I", raw, STUB-BASE+0x680) ==
                (0x10000009, 0xd538100a, 0xb94002cc, 0x52800906, 0xd61f00a0), "high code")
        stage_code = b"H"
        value = (VM - (XNU-STUB) + 0x680) | 1
    else:
        require(stop == TABLE_EXIT and tag == b"b17203" and n == 32009174, "different table carrier")
        stage_code = b"T"
        value, = struct.unpack_from("<Q", expected_tables(), 0x31c0 + 11*8)
    marker = b"K70U-XNU %s:%s:%08x" % (tag, stage_code, value & 0xffffffff)
    rows = [line for line in console.splitlines() if b"Linux version " in line]
    require(marker not in raw and len(rows) == 1 and
            b"Linux version 6.1.162-android14-11-gddab21e1a7ae " in rows[0] and
            rows[0].rstrip().endswith(b" SMP PREEMPT " + marker), "missing matching stage")
    require(b"All CPU(s) started at EL1" in console, "Linux EL disagrees")
    return f"{marker.decode()}, native exit {XNU+stop:#x}, EL1"


def evidence(body, kernel, console):
    require(body.startswith(b"ANDROID!") and len(body) >= 32014336, "boot v4 body")
    if body[44:68] != b"k70u.xnu=b17202:pending!":
        require(re.fullmatch(rb"k70u\.xnu=b[0-9a-f]{5}:pending!", body[44:68]), "invalid tag")
        return table_evidence(body, kernel, console)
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
