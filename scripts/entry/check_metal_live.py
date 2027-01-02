# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit live worker counters independently of UI residency or caller identity."""
import argparse
from pathlib import Path
import re


def audit(lines, *, allow_legacy=False, require_guard=False):
    samples = []
    row = {}
    prev = None
    timing = {"csffail", "csftime"}
    edge = {"csfedge", "csfexcept"}
    names = {"status", "csfstage", "csfpower", "csflive", "ioerrors", "faults"}
    for line in [*lines, "status"]:
        fields = re.sub(r"^\[\d+ \d\d:\d\d:\d\d\]\s+", "", line.strip()).split()
        if not fields or fields[0] not in names | timing | edge:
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
    bounded = bool(edge & samples[0].keys())
    guarded = 0
    initial_guarded = None
    observed_large_guards = 0
    prior_timing = (0, 0, 0)
    previous = (0,) * 6
    coherent = 0
    for row in samples:
        if timing & row.keys() != (timing if timed else set()) or (timed and not live):
            raise ValueError("incomplete or mixed worker timing")
        if edge & row.keys() != (edge if bounded else set()) or (bounded and not timed):
            raise ValueError("incomplete or mixed CSF boundary records")
        if bounded:
            e, x = row["csfedge"], row["csfexcept"]
            if any(x[k] for k in ("failed_bytes", "failed_span", "fatal", "fault")):
                raise ValueError(f"CS exception or failed execution at {x['uptime_ms']} ms, "
                                 f"fatal={x['fatal']:#x} fault={x['fault']:#x} "
                                 f"bytes={x['failed_bytes']} span={x['failed_span']}")
            n, size, span = e["guarded"], e["last_bytes"], e["last_span"]
            if (not guarded <= n < 0xffffffff or n != e["passed"]
                    or (not n and (size or span))
                    or (n and (span not in (8192, 16384, 32768, 65536) or size % 8
                               or not 0 <= span // 2 - size < 64))):
                raise ValueError("invalid guarded scope or failed submission")
            if initial_guarded is None:
                initial_guarded = n
            elif n > guarded and size > 4096:
                # Only the last guarded length is visible in each snapshot.
                observed_large_guards += 1
            guarded = n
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
    if require_guard:
        if initial_guarded is None or guarded <= initial_guarded:
            raise ValueError("no new guarded submission in capture")
        # csfedge is sampled after csflive. Do not certify a guard observed
        # during the last USB round until a subsequent completion confirms it.
        first = samples[0]["csflive"]
        if (samples[-2]["csfedge"]["guarded"] < guarded or success < guarded
                or success - first["successful"] < guarded - initial_guarded
                or big - first["large"] < observed_large_guards):
            raise ValueError("need matching completions after the last guard")
    start = samples[0]["status"]
    ms = row["status"]["uptime_ms"] - start["uptime_ms"]
    if ms <= 0:
        raise ValueError("empty time interval")
    evidence = f"successful={success} failed=0" if live else "legacy: completion count unknown"
    if bounded:
        evidence += f" guarded={guarded} passed={guarded} guarded_delta={guarded-initial_guarded}"
    if timed:
        evidence += f" max_us={prior_timing[0]} extended={prior_timing[1]} recovered={prior_timing[2]}"
    return (f"jobs={jobs} {evidence} large={big} maximum={maximum} last={last} rc={code}"
            f" frame_delta={counters[-1]-start['frame']} span_ms={ms}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--legacy", action="store_true", help="permit F46ev snapshots without csflive")
    parser.add_argument("--require-guard", action="store_true",
                        help="require a new successful ring-end submission within the capture")
    args = parser.parse_args()
    try:
        print(audit(args.log.read_text(encoding="utf-8-sig").splitlines(),
                    allow_legacy=args.legacy, require_guard=args.require_guard))
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
