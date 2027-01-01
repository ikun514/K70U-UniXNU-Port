# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check a single G720 --regions run and its matching F44 trace."""
import argparse
from pathlib import Path
from check_compute_backend import client, surface_io
from check_mali_resident import check_session, latency, read_client_log, require

FULL = "0,0,1220,2712"
PASSES = ((1, FULL), (4, FULL), (4, FULL), (1, FULL),
          (4, "0,71,1220,128"), (4, "1098,2587,122,125"))


CACHE_ORDER = ("nc", "wb", "wb", "nc", "wb", "wb")


def profile(backing):
    for i, (inc, rect) in enumerate(PASSES):
        if backing == "cache":
            yield 4, rect, CACHE_ORDER[i]
        else:
            yield inc, rect, backing


def verify(raw, text, backing):
    cache = backing == "cache"
    times = check_session(raw, (0, 0) + (1,)*6, (0, 0, 0) if cache else (2, 9, 2),
                          require_wb=cache)
    stages = list(latency(raw, times, entry=True, count=8))
    io = surface_io(raw)
    require(backing != "cache" or not io, "unexpected IOSurface activity")
    waits = verify_client(text, backing)
    for fence, wait in enumerate(waits, 3):
        require(wait >= sum(stages[fence-1]), f"short wait at fence {fence}")
    return times, stages, waits


def verify_client(text, backing):
    """Check userspace results alone when resident mode suppresses timing traces."""
    rows = [line.strip() for line in text.splitlines() if line.strip().startswith(
        ("BEGIN ", "INFO ", "PASS ", "FAIL", "SURFACE ", "REGION ", "MALI_RC="))]
    require(len(rows) >= 17 and rows[-1] == "MALI_RC=0", "incomplete region session")
    prefix = rows[:-13]
    require(not any(r.startswith("REGION ") for r in prefix), "extra region")
    waits = []
    for index, (inc, rect, mode) in enumerate(profile(backing)):
        fence = index + 3
        start = len(prefix) + 2*index
        require(rows[start] == f"REGION fence={fence} inc={inc} rect={rect}",
                f"wrong region or increment at fence {fence}")
        wait = client("\n".join(prefix + [rows[start+1], rows[-1]]), mode)
        waits.append(wait)
    return waits


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("pmsg", type=Path)
    p.add_argument("log", type=Path)
    p.add_argument("--backing", choices=("mmap", "iosurface", "cache"), required=True)
    args = p.parse_args()
    try:
        times, stages, waits = verify(args.pmsg.read_bytes(), read_client_log(args.log), args.backing)
    except (ValueError, OSError) as exc:
        p.error(str(exc))
    for fence, (inc, rect, mode) in enumerate(profile(args.backing), 3):
        print(f"fence={fence} backing={mode} inc={inc} rect={rect} execute_us={times[fence-1]} "
              f"kernel_us={sum(stages[fence-1])} wait_us={waits[fence-3]}")
    print("PASS two markers and six full-plane checks")
