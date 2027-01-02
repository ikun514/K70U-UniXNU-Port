# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Measure an opt-in v17 RGhA trial independently of startup and total CSF jobs."""
import argparse
from pathlib import Path
import re


ROW = re.compile(r"rgcounts uptime_ms=(\d+) frame=(\d+) rtt_ms=\d+(?:\.\d+)? "
                 r"attempts=(\d+) presented=(\d+) replaced=(\d+) failed=(\d+)")


def audit(lines):
    """Require two matching settled reads on each side of the live request."""
    prior = start = None
    for line in lines:
        line = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip())
        if not line.startswith("rgcounts"):
            continue
        m = ROW.fullmatch(line)
        if not m:
            raise ValueError("malformed conversion counters")
        row = tuple(map(int, m.groups()))
        if prior and any(a < b for a, b in zip(row, prior)):
            raise ValueError("regressed clock, frame or conversion counter")
        if row[2] > 40 or any(n > 40 for n in row[3:]):
            raise ValueError("more than one v17 conversion budget")
        # The four words are separate atomic loads. Do not require exact
        # conservation while an offer or panel commit is in progress.
        if row[2] > 8 and start is None:
            raise ValueError("no settled startup baseline")
        if prior and row[0] > prior[0] and row[2:] == prior[2:] and sum(row[3:]) == row[2]:
            if row[2] == 8:
                start = row
            settled = True
        else:
            settled = False
        prior = row
    if start is None or prior[2] <= 8:
        raise ValueError("no post-startup conversions")
    if not settled:
        raise ValueError("last conversion outcomes still outstanding or unstable")
    counts = tuple(a - b for a, b in zip(prior, start))
    return dict(zip(("span_ms", "frames", "attempts", "presented", "replaced", "failed"),
                    counts, strict=True))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("log", type=Path)
    args = cli.parse_args()
    try:
        result = audit(args.log.read_text(encoding="utf8").splitlines())
    except (OSError, ValueError) as exc:
        cli.error(str(exc))
    print(" ".join(f"{k}={v}" for k, v in result.items()))
    if not result["presented"] or result["failed"]:
        cli.error("missing successful presentation or conversion failure")
