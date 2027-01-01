# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check one RothkoComputeBackend --submit run with an explicit destination."""
import argparse
from pathlib import Path
import re

from boot_trace import EVENT
from check_mali_resident import check_session, latency, read_client_log, require


HEADER = [
    "BEGIN RothkoComputeBackend 24B156",
    "INFO gpu=0xc8700008 cores=12 range=23 regs=128",
    "PASS RothkoComputeBackend offscreen marker and sync",
]


def layer_client(text):
    """Validate one standalone --layer run, including the separate full audit."""
    lines = [s.strip() for s in text.splitlines() if s.strip()]
    require(len(lines) == 5 and lines[:3] == HEADER and lines[-1] == "MALI_RC=0",
            "expected one complete layer session")
    match = re.fullmatch(r"PASS layer src=2,2 dst=1050,189,90,89 scoped_bad=0 bad=0 "
                         r"corrupt=0 wait_us=([1-9][0-9]*)", lines[3])
    require(match, "failed layer placement, readback, guards or completion")
    return int(match[1])


def client(text, backing):
    lines = [line.strip() for line in text.splitlines()
             if line.strip().startswith(("BEGIN ", "INFO ", "PASS ", "FAIL", "SURFACE ", "MALI_RC="))]
    require(lines[:4] == HEADER + ["PASS RothkoComputeBackend imported marker and sync"],
            "missing backend capabilities or marker results")
    require(len(lines) >= 6 and lines[-1] == "MALI_RC=0", "missing client exit status")
    surface = lines[4:-2]
    if backing in ("nc", "wb"):
        require(not surface, "driver allocations must not try IOSurface")
        stride = 4928
    elif backing == "mmap":
        require(surface[:2] == ["SURFACE keys=4 created=0", "SURFACE keys=6 created=0"]
                and len(surface) == 3
                and re.fullmatch(r"SURFACE max_width=\d+ backing=mmap", surface[-1]),
                "missing mmap fallback")
        stride = 4928
    else:
        require(backing == "iosurface" and surface and surface[:-1] in (
            ["SURFACE keys=4 created=1"],
            ["SURFACE keys=4 created=0", "SURFACE keys=6 created=1"]),
            "missing IOSurface allocation")
        size = re.fullmatch(r"SURFACE bytes=(\d+) bpr=(\d+) aligned=1", surface[-1])
        require(size, "missing IOSurface layout")
        length, stride = map(int, size.groups())
        require(4880 <= stride <= 16384 and stride % 8 == 0 and length % 4096 == 0
                and stride*2712 <= length <= 64*1024*1024, "invalid IOSurface layout")
    match = re.fullmatch(
        rf"PASS linear backing={backing} bpr={stride} pixels=3308640 bad=0 "
        rf"padding={(stride-4880)*2712} corrupt=0 sync=1 wait_us=(\d+)", lines[-2])
    require(match and int(match[1]) > 0, "bad full frame or wait")
    return int(match[1])


def surface_io(raw):
    """Require the probe's known successful open before interpreting I/O."""
    control = False
    rows = []
    for tag, fields in EVENT.findall(raw):
        if tag == b"MENTRY" and not control:
            raise ValueError("no Mali IOOPEN before the first submission")
        if tag != b"MSURFIO":
            continue
        provider, op, packed = (int(v, 16) for v in fields.split()[1:])
        arg, result = packed >> 32, packed & 0xffffffff
        require(1 <= provider <= 4 and 1 <= op <= 4, "unknown surface event")
        if provider == 4:
            if op == 3:
                require(not control and not arg and not result, "bad Mali IOOPEN control")
                control = True
            continue
        rows.append((provider, op, arg, result))
    require(control, "missing Mali IOOPEN control")
    return rows


def verify(raw, text, backing):
    wait = client(text, backing)
    times = check_session(raw, (0, 0, 1), (2, 1, 2))
    stages = list(latency(raw, times, entry=True, count=3))
    require(wait >= sum(stages[-1]), "wait shorter than kernel interval")
    return times, stages, wait


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--backing", choices=("mmap", "iosurface"), required=True)
    parser.add_argument("--require-io", action="store_true",
                        help="require the 0064 Mali service open control before submission")
    args = parser.parse_args()
    try:
        raw = args.pmsg.read_bytes()
        hw, stages, wait = verify(raw, read_client_log(args.log), args.backing)
        if args.require_io:
            rows = surface_io(raw)
            print(f"Mali IOOPEN ok, IOSurface records={len(rows)}")
            for provider, op, arg, result in rows:
                print(f"provider={provider} op={op} arg={arg} result={result:#010x}")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f"PASS backend=RothkoComputeBackend backing={args.backing} hardware_us={hw} "
          f"linear_stages_us={stages[-1]} wait_us={wait}")
