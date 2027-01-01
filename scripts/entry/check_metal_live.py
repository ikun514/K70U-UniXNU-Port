# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit F46ev/ew worker counters independently of UI residency or caller identity."""
import argparse
from pathlib import Path
import re


def audit(lines, *, allow_legacy=False):
    samples = []
    row = {}
    prev = None
    timing = {"csffail", "csftime"}
    names = {"status", "csfstage", "csfpower", "csflive", "ioerrors", "faults"}
    for line in [*lines, "status"]:
        fields = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip()).split()
        if not fields or fields[0] not in names | timing:
            continue
        key = fields[0]
        if key == "status" and row:
            if not names - {"csflive"} <= row.keys():
                raise ValueError("incomplete worker sample")
            samples.append(row)
            row = {}
        if fields == ["status"]:
            continue
        if key in row or (key != "status" and "status" not in row):
            raise ValueError("duplicate or ungrouped worker data")
        row[key] = {k: int(v, 0) for k, v in (f.split("=", 1) for f in fields[1:]) if k != "rtt_ms"}
        t = row[key]["uptime_ms"]
        if prev is not None and t < prev:
            raise ValueError("device clock regressed")
        prev = t

    if len(samples) < 2:
        raise ValueError("need at least two snapshots")
    live = "csflive" in samples[0]
    if not live and not allow_legacy:
        raise ValueError("no completion counter, use --legacy only for F46ev")
    timed = bool(timing & samples[0].keys())
    prior_timing = (0, 0, 0)
    previous = (0,) * 6
    coherent = 0
    for row in samples:
        if timing & row.keys() != (timing if timed else set()) or (timed and not live):
            raise ValueError("incomplete or mixed worker timing")
        if timed:
            f, t = row["csffail"], row["csftime"]
            if f["phase"] or t["failure_us"]:
                raise ValueError(f"hardware failure at {f['uptime_ms']} ms, phase={f['phase']}, "
                                 f"extract={f['extract']}, duration_us={t['failure_us']}")
            current_timing = t["max_us"], t["extended"], t["recovered"]
            if (t["recovered"] != t["extended"] or any(a < b or a > 0xffffffff
                    for a, b in zip(current_timing, prior_timing))):
                raise ValueError("invalid worker timing or unrecovered job")
            prior_timing = current_timing
        if ("csflive" in row) != live:
            raise ValueError("mixed worker formats")
        if any(row["ioerrors"][k] for k in ("vrerr", "bioerr", "nospace")):
            raise ValueError("storage errors")
        if row["faults"]["kstate"] or row["faults"]["vmerr"]:
            raise ValueError("kernel or VM errors")
        power = row["csfpower"]
        if power["mmu_irq"] or power["final_status"]:
            raise ValueError("MMU or GPU status error")
        s = row["csfstage"]
        jobs, maximum, packed, result = (s[k] for k in
                                         ("stage", "allocation", "shared_offset", "shared_bytes"))
        last, code = result & 0xffffff, result >> 24
        large, failed = packed & 65535, packed >> 16
        if (not 0 <= packed <= 0xffffffff or failed or large > jobs or bool(large) != (maximum > 4096)
                or maximum % 8 or last % 8 or not 0 <= last <= maximum <= 65536
                or (jobs and (not last or code != 1)) or (not jobs and (maximum or result))):
            raise ValueError(f"invalid stage or worker failure at {s['uptime_ms']} ms: "
                             f"jobs={jobs}, failed={failed}, rc={code}, bytes={last}")
        total, success, big = jobs, 0, large
        if live:
            c = row["csflive"]
            total, success, errors, big = (c[k] for k in ("jobs", "successful", "failed", "large"))
            if (total < jobs or success != total or errors or not large <= big <= total
                    or (large != 65535 and big - large > total - jobs)
                    or (total == jobs and min(big, 65535) != large)):
                raise ValueError("worker accounting mismatch or failure")
            # New work may finish between the two independent USB reads.
            if total == jobs and total:
                coherent += 1
        counters = (jobs, maximum, large, total, big, row["status"]["frame"])
        if any(a < b or a >= 0xffffffff for a, b in zip(counters, previous)):
            raise ValueError("counter regressed or saturated")
        previous = counters
    if not jobs or not power["steps"] or not row["status"]["frame"]:
        raise ValueError("no live job or preview")
    if live and (not coherent or total != jobs):
        raise ValueError("need a matching final snapshot")
    start = samples[0]["status"]
    ms = row["status"]["uptime_ms"] - start["uptime_ms"]
    if ms <= 0:
        raise ValueError("empty time interval")
    evidence = f"successful={success} failed=0" if live else "legacy: completion count unknown"
    if timed:
        evidence += f" max_us={prior_timing[0]} extended={prior_timing[1]} recovered={prior_timing[2]}"
    return (f"jobs={jobs} {evidence} large={big} maximum={maximum} last={last} rc={code}"
            f" frame_delta={counters[-1]-start['frame']} span_ms={ms}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--legacy", action="store_true", help="permit F46ev snapshots without csflive")
    args = parser.parse_args()
    try:
        print(audit(args.log.read_text(encoding="utf-8-sig").splitlines(), allow_legacy=args.legacy))
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
