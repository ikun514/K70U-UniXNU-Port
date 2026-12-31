# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic sealed traces for the owner-only client and no-request baseline."""
from pathlib import Path
import sys
import zlib
import struct

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
from check_gpu_client import GPU_TAGS, check


def seal(events):
    data = bytearray(b"K70U-F44:UFSIN!\n")
    for i, (name, a, b, c) in enumerate(events, 1):
        ticket = i * 1000 if name in ("GCLIENT", "APPEXEC") else 0
        data.extend(f"[S]{name}: {ticket:#x} {a:#x} {b:#x} {c:#x}\n".encode())
    return bytes(data) + f"F44:R5:{zlib.crc32(data):08x}\n".encode()


def test_client():
    start = [("CPUDISP", 1, 0, 136), ("CPUDISP", 2, 0, 0), ("CPUDISP", 3, 1, 1),
             ("CPUDISP", 4, 1, 1), ("GCLIENT", 1, 1, 0)]
    idle = start + [("GCLIENT", 5, 0, 0)]
    output = "verified=384/384\nstatus=0 method=0\n"
    live = start + [("APPEXEC", 15, 0, 311),
        ("GCLIENT", 2, 5, 0), ("GREF", 31, 0, 0), ("GREF", 38, 1, 0), ("GREF", 39, 1, 1),
        ("GDVM", 1, 0xc000000d, 3), ("GCLK", 1, 64, 1), ("GFENCE", 168, 1, 1),
        ("GAPPEND", 256, 224, 480), ("GFIRST", 168, 0x4b37305543534630, 1),
        ("GQUEUE", 480, 1, 6), ("GRESULT", 0x4b37305543534631, 1, 0xffffff),
        ("GCLIENT", 3, 0xffffff, 0xffffff), ("GPRE", 0x86, 0x87, 0x100),
        ("GRESET", 256, 0, 0), ("GASEND", 1, 0, 0), ("GDVM", 2, 0xc000000d, 3),
        ("GCLK", 2, 64, 0x87), ("GQUIET", 63, 7, 0), ("GREF", 40, 1, 1),
        ("GCLIENT", 4, 1, 0), ("GCLIENT", 5, 5, 1),
        ("GREF", 41, 1, 0), ("GREF", 32, 1, 0), ("GREF", 33, 0, 0), ("GREF", 34, 0, 0)]
    assert check(seal(idle)) == [5000, 6000]
    def packet(items, ticket=0):
        rows = [struct.pack("<IIQQQ", GPU_TAGS.index(name)+1, ticket, a, b, c)
                for name, a, b, c in items if name in GPU_TAGS]
        data = struct.pack("<4sI", b"GPU1", len(rows))+b"".join(rows)
        return data+struct.pack("<I", zlib.crc32(data))

    assert len(check(seal(live), output, packet(live))) == 5
    for usb in (packet(live[:-1]), packet(live, 1), packet(live)+b"trailing", seal(live)):
        try:
            check(seal(live), output, usb)
        except ValueError:
            continue
        raise AssertionError("accepted mismatched USB evidence")

    def reject(raw, text):
        try:
            check(raw, text)
        except ValueError:
            return
        raise AssertionError("accepted damaged evidence")

    for events, text in ((idle, None), (live, output)):
        for i in range(len(events)):
            reject(seal(events[:i]+events[i+1:]), text)
            reject(seal(events[:i]+events[i: i+1]+events[i:]), text)
        for tag in ("GPIXEL", "GSCAN", "GREF", "GBLEND", "GWORK", "GTILE"):
            reject(seal(events+[(tag, 1, 1, 1)]), text)
        reject(seal(events)+b"extra", text)
        reject(seal(events).replace(b"0x88", b"0x89"), text)
    reject(seal(live), None)
    for failed in (("APPEXEC", 15, 1, 311), ("APPEXEC", 15, 0, 0), ("APPEXEC", 14, 0, 311)):
        reject(seal(start+[failed]+live[len(start)+1:]), output)
    reject(seal(idle), output)
    reject(seal(live), output.replace("384/", "383/"))
    reject(seal(live), output.replace("status=0", "status=9"))
    for item in (("GCLIENT", 4, 0, 0), ("GCLIENT", 3, 1, 1), ("GQUIET", 63, 7, 1),
                 ("GREF", 34, 1, 0), ("GQUEUE", 480, 0, 6)):
        bad = [item if x[:2] == item[:2] else x for x in live]
        reject(seal(bad), output)
    print("idle and client traces passed with missing, duplicate, payload, power and stdout faults")


if __name__ == "__main__":
    test_client()
