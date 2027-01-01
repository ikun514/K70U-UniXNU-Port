# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Correlate the three timed HID gestures with live GPU and preview counters.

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
    order = [("WINDOW", 0, 0)] + [("SWIPE", i, j) for i in (1, 2, 3) for j in (1, 2)]
    if [e[:3] for e in events] != order:
        raise ValueError("expected one display window and three complete ordered gestures")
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
    # One complete schedule per capture. Later images can wait up to
    # two more startup censuses for a bright lock screen.
    delay = events[1][3] - events[0][3]
    if delay >= 150000:
        due_times = (200, 240, 280)
    elif delay < 115000:
        due_times = (112, 127, 142)
    else:
        first = min((117, 122, 127), key=lambda t: abs(t * 1000 - delay))
        due_times = (first, 137, 152)
    for step in (1, 2, 3):
        begin, end = (events[i][3] for i in (2 * step - 1, 2 * step))
        due = events[0][3] + 1000 * due_times[step - 1]
        if not due - 500 <= begin <= due + 2000 or not 200 <= end - begin <= 1500:
            raise ValueError(f"step {step} outside timed window")
        # Require both USB reads to be on the same side of the complete gesture.
        before = [s for s in samples if begin - 2500 <= s[0] <= s[1] < begin]
        after = [s for s in samples if end + 2000 <= s[0] <= s[1] <= end + 5000]
        if not before or not after:
            raise ValueError(f"step {step} lacks adjacent samples")
        a, b = before[-1], after[-1]
        frames, jobs = b[2] - a[2], b[3] - a[3]
        if min(frames, jobs) <= 0:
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
