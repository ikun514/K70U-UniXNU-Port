#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Correlate one N12 probe readback with an isolated CSF completion."""
import argparse
from pathlib import Path
import re


def audit(probe, meter):
    lines = [line.strip() for line in probe.splitlines() if line.startswith("RGHA")]
    expected = [
        r"RGHA_BEGIN",
        r"RGHA src=9792 dst=4992 cs=176 groups=153x678",
        r"RGHA submit_wait_us=([1-9]\d*) readback_sync_us=([1-9]\d*)",
        r"RGHA pixels=3308640 bad=0 padding=303744 corrupt=0 source_rows_changed=0",
        r"RGHA PASS path=IOAcceleratorES rc=0",
        r"RGHA_RC=0",
    ]
    if len(lines) != len(expected):
        raise ValueError("need exactly one complete device readback")
    times = None
    for index, (pattern, line) in enumerate(zip(expected, lines)):
        m = re.fullmatch(pattern, line)
        if not m:
            raise ValueError(f"inconsistent probe output at record {index + 1}")
        if m.groups():
            times = tuple(map(int, m.groups()))
    # The collector closes ECM for the SSH interval, then resumes on the
    # same boot. Never assign a concurrent compositor job to this probe.
    starts = re.findall(r"^probe \d+ uptime (\d+) jobs (\d+) frames (\d+)$", probe, re.M)
    if not starts:
        raise ValueError("missing probe boundary")
    stamp, jobs, frame = map(int, starts[-1])
    before, after = {}, {}
    previous = 0
    for line in meter.splitlines():
        words = line.split()
        if not words or words[0] not in ("csflive", "csfstage"):
            continue
        row = dict(item.split("=", 1) for item in words[1:])
        clock = int(row["uptime_ms"])
        if clock < previous:
            raise ValueError("device clock regressed")
        previous = clock
        if clock <= stamp:
            before[words[0]] = row
        else:
            after.setdefault(words[0], row)
    for i, side in enumerate((before, after)):
        if len(side) != 2:
            raise ValueError("need stage and completion snapshots on both sides")
        live, stage = side["csflive"], side["csfstage"]
        if (int(stage["stage"]) != jobs+i or int(live["jobs"]) != jobs+i or
                int(live["successful"]) != jobs+i or int(live["failed"]) or
                int(live["frame"]) != frame or int(stage["frame"]) != frame):
            raise ValueError("no isolated completion at an unchanged display frame")
    if (int(after["csfstage"]["shared_bytes"], 0) != (1 << 24) + 176 or
            after["csflive"]["large"] != before["csflive"]["large"]):
        raise ValueError("expected one successful 176-byte root")
    return (f"G720 RGhA verified, job={jobs+1} frame={frame} pixels=3308640 "
            f"submit_wait_us={times[0]} readback_sync_us={times[1]}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=Path)
    parser.add_argument("meter", type=Path)
    args = parser.parse_args()
    try:
        print(audit(args.probe.read_text(encoding="utf8"), args.meter.read_text(encoding="utf8")))
    except (KeyError, ValueError) as exc:
        parser.error(str(exc))
