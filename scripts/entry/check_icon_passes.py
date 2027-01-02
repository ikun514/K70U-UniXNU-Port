# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Summarize F46fp lab texture counters. A group spans multiple USB polls."""
import argparse
from pathlib import Path
import re

from usb_debug import FORMAT_FIELDS, GLASS_FIELDS, ICON_FIELDS, ORIGIN_FIELDS


AREA_FIELDS = {
    "icbounds": "prepared expanded prepared204 expanded204",
    "icclip": "draws204 scissor204 top608 bottom672",
}


MASKS = {f"fmt{i}": i for i in range(0, 120, 24)}


def groups(lines, *, areas=False, formats=False, origins=False, glass=False):
    fields = dict(ICON_FIELDS)
    if areas or formats or origins or glass:
        fields.update(AREA_FIELDS)
    if formats or origins or glass:
        fields.update(FORMAT_FIELDS)
    if origins or glass:
        fields.update(ORIGIN_FIELDS)
    if glass:
        fields.update(GLASS_FIELDS)
    keys = list(fields)
    group = {}
    previous_ms = -1
    for line in lines:
        words = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip()).split()
        if not words:
            continue
        name = words[0]
        if name == "status":
            if group:
                raise ValueError("incomplete icon report")
            continue
        if name not in fields:
            continue
        if name != keys[len(group)]:
            raise ValueError("missing, duplicate or out-of-order icon counter")
        labels = ["uptime_ms", "frame", "rtt_ms", *fields[name].split()]
        if len(words) != len(labels) + 1:
            raise ValueError("wrong field count")
        values = {}
        for k, field in zip(labels, words[1:], strict=True):
            key, sep, value = field.partition("=")
            if k != key or not sep or not re.fullmatch(r"\d+(?:\.\d+)?" if k == "rtt_ms" else r"\d+", value):
                raise ValueError("invalid icon field")
            if k != "rtt_ms":
                values[k] = int(value)
        ms = values.pop("uptime_ms")
        frame = values.pop("frame")
        if ms < previous_ms or any(n > 50_000_000 for n in values.values()):
            raise ValueError("device clock regressed or count outside lab range")
        if any(n >= 1 << 24 for k, n in values.items() if k in MASKS):
            raise ValueError("format mask exceeds 24 bits")
        previous_ms = ms
        if not group:
            start_ms = ms
        group[name] = values
        if len(group) == len(keys):
            yield start_ms, ms, frame, group
            group = {}
    if group:
        raise ValueError("truncated icon report")


def summary(lines, *, areas=False, formats=False, origins=False, glass=False):
    last = first = None
    count = updates = 0
    for start, end, frame, group in groups(lines, areas=areas, formats=formats, origins=origins, glass=glass):
        count += 1
        if last and any((n & last[name][k]) != last[name][k] for name, values in group.items()
                        for k, n in values.items() if k in MASKS):
            raise ValueError("format mask lost bits")
        if last and any(n < last[name][k] for name, values in group.items() for k, n in values.items()):
            raise ValueError("counter regression, check producer restart or interleaved reports")
        completed = group["icother"]["completed"]
        if completed and first is None:
            first = start
        if completed and (not last or completed != last["icother"]["completed"]):
            updates += 1
        last = group
    if first is None or updates < 2:
        raise ValueError("need at least two observed changes to the completed counter")
    if (areas or formats or origins or glass) and not last["icbounds"]["prepared"]:
        raise ValueError("no RGBA16F display load preparations recorded")
    meta = dict(groups=count, updates=updates, first_ms=first, last_ms=end, frame=frame)
    if formats or origins or glass:
        masks = {**last["icmask"], **last["icview"]}
        ids = [base + bit for k, base in MASKS.items() for bit in range(24)
               if masks[k] & (1 << bit)]
        # These pages are polled separately, so do not equate sums across pages.
        if not last["icbind"]["size204"] or not (ids or masks["outside"]):
            raise ValueError("no sampled 204x204 descriptor evidence")
        meta["format_ids"] = ",".join(map(str, ids)) or "outside"
    return meta, last


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--areas", action="store_true", help="require the v10 framebuffer and scissor pages")
    parser.add_argument("--formats", action="store_true",
                        help="also require area and sampled 204x204 descriptor pages")
    parser.add_argument("--origins", action="store_true",
                        help="also require v13 204x204 origin and pixel sampling pages")
    parser.add_argument("--glass", action="store_true",
                        help="also require v14 Liquid Glass / barrier telemetry page")
    args = parser.parse_args()
    try:
        meta, report = summary(args.log.read_text(encoding="utf8").splitlines(), areas=args.areas,
                               formats=args.formats, origins=args.origins, glass=args.glass)
    except ValueError as exc:
        parser.error(str(exc))
    for name, row in [("observed", meta), *report.items()]:
        print(name, *(f"{k}={v}" for k, v in row.items()))
