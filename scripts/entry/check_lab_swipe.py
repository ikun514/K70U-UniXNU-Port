# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Correlate the timed HID gestures with live GPU and preview counters.

Use ACM and a continuous USB capture from the same boot. Counter movement
alone cannot establish the contents of a displayed page.
"""
import argparse
from pathlib import Path
import re

import check_metal_live


def audit(acm, watch):
    events = []
    for line in acm:
        if "K70U SWIPE" in line or "K70U WINDOW" in line:
            m = re.fullmatch(r"(?:\d+(?:[.,]\d+)? )?K70U (SWIPE|WINDOW) "
                             r"(\d{10}) (\d{10}) (\d{10})", line.strip())
            if not m:
                raise ValueError("malformed event")
            events.append((m[1], int(m[2]), int(m[3]), int(m[4])))
    retry = any(e[0] == "SWIPE" and e[1] == 4 for e in events)
    steps = (1, 4, 2, 3) if retry else (1, 2, 3)
    order = [("WINDOW", 0, 0)] + [("SWIPE", i, j) for i in steps for j in (1, 2)]
    if [e[:3] for e in events] != order:
        raise ValueError("expected one display window and complete ordered gestures")
    watch = list(watch)
    check_metal_live.audit(watch)
    samples = []
    for line in watch:
        fields = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip()).split()
        if not fields or fields[0] not in ("status", "csflive"):
            continue
        row = dict(f.split("=", 1) for f in fields[1:])
        if fields[0] == "status":
            if int(row["reports"]):
                raise ValueError("physical reports in test")
            t, frame = int(row["uptime_ms"]), int(row["frame"])
        else:
            samples.append((t, int(row["uptime_ms"]), frame, int(row["successful"])))
    results = []
    # One complete schedule per capture. A native-page boot can present
    # its first clock a full 30 s earlier. Keep the older 112 s sequence.
    delay = events[1][3] - events[0][3]
    if delay >= 150000:
        due_times = (200, 240, 280)
    elif 111500 <= delay <= 114000:
        due_times = (112, 127, 142)
    else:
        first = min((87, 92, 97, 117, 122, 127), key=lambda t: abs(t * 1000 - delay))
        due_times = (first, 137, 152)
    if retry and due_times[0] in (112, 200):
        raise ValueError("unexpected repeat in legacy schedule")
    initial_frame = None
    for index, step in enumerate(steps):
        begin, end = (events[i][3] for i in (2 * index + 1, 2 * index + 2))
        due = events[0][3] + 1000 * (132 if step == 4 else due_times[step - 1])
        minimum = 120 if step == 4 else 200
        if not due - 500 <= begin <= due + 2000 or not minimum <= end - begin <= 1500:
            raise ValueError(f"step {step} outside timed window")
        # Require both USB reads to be on the same side of the complete gesture.
        before = [s for s in samples if begin - 2500 <= s[0] <= s[1] < begin]
        until = end + 5000
        if index + 1 < len(steps):
            until = min(until, events[2 * index + 3][3] - 1)
        after = [s for s in samples if end + 2000 <= s[0] <= s[1] <= until]
        if not before or not after:
            raise ValueError(f"step {step} lacks adjacent samples")
        a, b = before[-1], after[-1]
        frames, jobs = b[2] - a[2], b[3] - a[3]
        if retry and step == 1:
            if frames or not a[2]:
                raise ValueError("repeat needs a stationary lock frame")
            initial_frame = a[2]
        elif step == 4 and a[2] != initial_frame:
            raise ValueError("lock frame changed before repeat")
        elif min(frames, jobs) <= 0:
            raise ValueError(f"step {step} no progress frames={frames} jobs={jobs}")
        results.append(f"step={step} start_ms={begin} duration_ms={end-begin} "
                       f"sample_ms={a[0]}..{b[1]} frames={frames} successful={jobs}")
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("acm", type=Path)
    parser.add_argument("watch", type=Path)
    args = parser.parse_args()
    try:
        raw = args.acm.read_bytes()
        encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        print(*audit(raw.decode(encoding).splitlines(),
                     args.watch.read_text(encoding="utf-8-sig").splitlines()), sep="\n")
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
