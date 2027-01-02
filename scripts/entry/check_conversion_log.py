# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Validate the short, append-only RGhA journal independently of ACM and pmsg."""
import argparse
from pathlib import Path
import re
import check_lab_rgha
from usb_debug import CONVERSION_OPS

PAIR = re.compile(r"(rglog\d+) uptime_ms=(\d+) frame=\d+ rtt_ms=[\d.]+ "
                  r"word0=(\d+) us0=(\d+) word1=(\d+) us1=(\d+)")


def snapshot(lines):
    """Keep one whole ordered query group. Verify prior rows stay immutable."""
    names = list(CONVERSION_OPS)
    fixed, seen, prev = {}, set(), 0
    rows = []
    last = None
    for line in lines:
        line = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip())
        if not line.startswith("rglog"):
            continue
        m = PAIR.fullmatch(line)
        if not m or m[1] not in CONVERSION_OPS:
            raise ValueError("malformed conversion row")
        if m[1] == names[0]:
            seen.clear()
            rows = []
        if len(seen) >= len(names) or m[1] != names[len(seen)]:
            raise ValueError("conversion rows out of order")
        seen.add(m[1])
        ms = int(m[2])
        if ms < prev:
            raise ValueError("device clock regressed")
        prev = ms
        for i in (3, 5):
            word, us = int(m[i]), int(m[i+1])
            if max(word, us) >= 2**32 or bool(word) != bool(us) or us // 1000 > ms + 1:
                raise ValueError("invalid conversion row")
            slot = len(rows)
            if word:
                fixed.setdefault(slot, (word, us))
            if slot in fixed and fixed[slot] != (word, us):
                raise ValueError("journal changed during this boot")
            rows.append((word, us))
        if len(seen) == len(names):
            last = rows
    if last is None or not fixed or len(fixed) != max(fixed) + 1:
        raise ValueError("missing or gapped conversion journal")
    if any(last[i] != row for i, row in fixed.items()):
        raise ValueError("incomplete final conversion group")
    return last[:len(fixed)]


def audit(lines):
    events, pulses = [], []
    previous = 0
    for word, us in snapshot(lines):
        if us < previous:
            raise ValueError("out-of-order conversion timestamp")
        previous = us
        tag = word >> 24
        if 128 <= tag <= 135:
            seq, ink, state = tag - 127, word & 0x3fffff, (word >> 22) & 3
            if ink > 1220 * 2712:
                raise ValueError("impossible nonblack count")
            pulses.append(f"MCOMMIT sequence={seq} nonblack={ink} pulse={state} us32={us}")
        else:
            events.append(f"K70U RGFRAME {tag:010d} {word & 0xffffff:010d} {us//1000:010d}")
    return check_lab_rgha.audit(events, pulses)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("watch", type=Path)
    args = cli.parse_args()
    try:
        result = audit(args.watch.read_text(encoding="utf8").splitlines())
        print(result)
        if not result["matched"] or result["full_pulse"] != result["matched"]:
            raise ValueError("no match or missing full pulse")
    except (OSError, ValueError) as exc:
        cli.error(str(exc))
