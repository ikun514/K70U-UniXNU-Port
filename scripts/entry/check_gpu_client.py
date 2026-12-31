# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the opt-in G720 service in one sealed boot, separately from display blending."""
import argparse
import struct

from boot_trace import EVENT
from pathlib import Path

from check_offscreen import START, GPU_TAGS, check_fence, check_power, decode


def match_usb(raw, usb):
    if not usb.startswith(b"GPU1"):
        raise ValueError("expected GPU1 for the independent capture")
    # The shared decoder checks the header, size, tag IDs and CRC.
    list(decode(usb))
    primary = []
    for record in EVENT.finditer(raw):
        tag = record[1].decode()
        if tag in GPU_TAGS:
            words = tuple(int(field, 16) for field in record[2].split())
            primary.append((GPU_TAGS.index(tag)+1, *words))
            if tag == "GREF" and words[1:] == (34, 0, 0):
                break
    if (not primary or primary[-1][0] != 1 or primary[-1][2:] != (34, 0, 0) or
            primary != list(struct.iter_unpack("<IIQQQ", usb[8:-4]))):
        raise ValueError("GPU1 differs from PMSG through power release")
    return len(primary)


def check(raw, client=None, usb=None):
    rows = list(decode(raw))
    if (len(START.findall(raw)) != 1 or not rows or not rows[0].startswith("RESET ") or
            not rows[0].endswith("crc=ok trailing=0")):
        raise ValueError("need one complete PMSG capture")
    if usb is not None:
        if client is None:
            raise ValueError("idle mode has no sealed GPU1 capture")
        match_usb(raw, usb)
    tags = set(GPU_TAGS) - {"MSWAP", "MQUEUE", "MCOMMIT"}
    events = []
    phases = []
    launched = None
    for line in rows:
        name, _, rest = line.partition(" ")
        if client is not None and line.startswith("APPEXEC service=rothko-over "):
            image = dict(pair.split("=", 1) for pair in rest.split())
            if (launched is not None or len(phases) != 1 or int(image["pid"]) <= 1 or
                    image["error"] != "0"):
                raise ValueError("unexpected or failed client image activation")
            launched = int(image.get("us32", 0))
        if name not in tags | {"CPUDISP", "GCLIENT", "GCLK", "GDVM"}:
            continue
        fields = {k: int(v, 0) for k, v in (pair.split("=") for pair in rest.split())}
        if name == "GCLIENT":
            stamp = fields.pop("us32", 0)
            if not 0 < stamp <= 0xffffffff or (phases and stamp <= phases[-1]):
                raise ValueError("invalid client stage timestamps")
            phases.append(stamp)
        events.append((name, tuple(fields.values())))

    def take(tag, values=None):
        if not events or events[0][0] != tag:
            raise ValueError(f"missing or reordered {tag}")
        actual = events.pop(0)[1]
        if values is not None and values != actual:
            raise ValueError(f"{tag} mismatch: {actual}")
        return actual

    for expected in ((1, 0, 136), (2, 0, 0), (3, 1, 1), (4, 1, 1)):
        take("CPUDISP", expected)
    take("GCLIENT", (1, 1, 0))
    if client is None:
        take("GCLIENT", (5, 0, 0))
    else:
        if launched is None or len(phases) != 5 or not phases[0] < launched < phases[1]:
            raise ValueError("need successful client activation before staging")
        check_fence(raw, append=True)
        check_power(raw, "released", client=True)
        take("GCLIENT", (2, 5, 0))
        # The power checker validates the reference counts and shutdown values.
        for _ in range(3):
            take("GREF")
        if take("GDVM")[0] != 1 or take("GCLK")[0] != 1:
            raise ValueError("missing initial GPU power samples")
        take("GFENCE")
        take("GAPPEND")
        take("GFIRST", (168, 0x4b37305543534630, 1))
        take("GQUEUE", (480, 1, 6))
        take("GRESULT", (0x4b37305543534631, 1, 0xffffff))
        take("GCLIENT", (3, 0xffffff, 0xffffff))
        for tag in ("GPRE", "GRESET", "GASEND"):
            take(tag)
        if take("GDVM")[0] != 2 or take("GCLK")[0] != 2:
            raise ValueError("missing final GPU power samples")
        take("GQUIET")
        take("GREF")
        take("GCLIENT", (4, 1, 0))
        take("GCLIENT", (5, 5, 1))
        for _ in range(4):
            take("GREF")
        if client.splitlines() != ["verified=384/384", "status=0 method=0"]:
            raise ValueError("missing exact independent client comparison and successful close")
    if events:
        raise ValueError(f"unexpected event {events[0][0]}")
    return phases


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--idle", action="store_true", help="require zero staging, queue or power events")
    mode.add_argument("--client", type=Path, help="standalone client stdout from the same boot")
    parser.add_argument("--match-usb", type=Path, help="compare every GPU1 record including its ticket")
    args = parser.parse_args()
    try:
        usb = args.match_usb.read_bytes() if args.match_usb else None
        stamps = check(args.pmsg.read_bytes(), args.client.read_text("ascii") if args.client else None, usb)
        if usb:
            print(f"GPU1 matched {(len(usb)-12)//32} events through power release")
        print("service registered, stage times (us)", *stamps)
        print("idle through cutoff" if args.idle else "384 pixels matched, references released")
    except (OSError, ValueError) as exc:
        raise SystemExit(str(exc))
