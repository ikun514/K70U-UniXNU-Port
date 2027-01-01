# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check USB continuity and recurring UI service samples after 180 s."""
import argparse
from pathlib import Path


def scan_report(samples):
    """Only compare status snapshots taken after both resident clocks advanced."""
    if len(samples) < 2:
        return "no continuous post-window digitizer samples"
    polls = reports = frames = stalled = 0
    # All three counters are unsigned 32-bit. A reset is not a plausible
    # rollover unless the modular delta fits within the sampling interval.
    for prior, cur in zip(samples, samples[1:]):
        ms = cur[0] - prior[0]
        dp, dr, df = ((b-a) & 0xffffffff for a, b in zip(prior[1:], cur[1:]))
        if ms <= 0 or dp > ms + 1 or df > ms + 1 or dr > dp:
            raise ValueError("inconsistent digitizer or frame counter")
        polls += dp
        reports += dr
        frames += df
        stalled += int(dp == 0)
    if not polls:
        return "no poll advancement (legacy FTSCAN limit or inactive input)"
    span = samples[-1][0] - samples[0][0]
    return (f"resident interval {span} ms, polls={polls}, mean_ms={span/polls:.3f}, "
            f"zero_poll_intervals={stalled}, HID_reports={reports}, frame_delta={frames}")


def check(lines, *, dedicated_no_log=False):
    required = {"boot", "data", "progress", "ioerrors", "spring", "backboard"}
    previous = start = identity = None
    cycles = elapsed = 0
    progress_at = [None, None]
    initial = latest = None
    scans = []
    ui_signals = []
    missing_counts = False
    row = {}
    for line in [*lines, "status"]:
        fields = line.split()
        if not fields:
            continue
        name = fields[0]
        if name == "status":
            if required <= row.keys():
                ui = [row[n] for n in ("spring", "backboard")]
                phases = tuple(int(p["sample_s"]) for p in ui)
                if min(phases) >= 180:
                    boot, data, progress, io = (row[n] for n in ("boot", "data", "progress", "ioerrors"))
                    pids = tuple(int(p["pid"]) for p in ui)
                    current = (data["vst"], *pids, boot["ring"])
                    valid_log = boot["armed"] == "5" and boot["ring"] == "0"
                    if dedicated_no_log:
                        valid_log = (data["vst"] == "2" and boot["armed"] == "0"
                                     and boot["ring"] in {"2", "3"})
                    if (boot["tries"] != "5" or not valid_log or boot["wdt_ready"] != "1"
                            or min(pids) < 2 or pids[0] == pids[1]
                            or data["vst"] not in {"1", "2"} or data["stage"] != "8"
                            or data["error"] != "0" or data["dirs"] != "197"
                            or progress["timed"] != "1" or progress["mismatches"] != "0"
                            or any(io[key] != "0" for key in ("vrerr", "bioerr", "nospace"))):
                        raise ValueError("invalid startup or storage evidence")
                    if identity and identity != current:
                        raise ValueError("UI service restarted or Data mode changed")
                    identity = current
                    first = int(row["status"]["uptime_ms"])
                    last = max(int(p["uptime_ms"]) for p in row.values())
                    if first < 180000 or last - first > 10000:
                        raise ValueError("invalid census timing")
                    if any(t % 10 or t*1000 > last for t in phases) or abs(phases[0]-phases[1]) > 10:
                        raise ValueError("inconsistent UI sample clocks")
                    if start is None:
                        start = last
                        initial = phases
                    for i, phase in enumerate(phases):
                        if latest and not 0 <= phase-latest[i] <= 20:
                            raise ValueError("UI sample clock regressed or jumped")
                        if not latest or phase != latest[i]:
                            progress_at[i] = last
                        elif first - progress_at[i] > 20000:
                            raise ValueError("stale UI process sample")
                    if "faults" in row:
                        counts = tuple(int(row["faults"][k]) for k in ("apptrap", "appfault"))
                        if any(n < 0 or n > 0xffffffff for n in counts):
                            raise ValueError("invalid application fault counts")
                        if ui_signals and any(a > b for a, b in zip(ui_signals[-1], counts)):
                            raise ValueError("application fault count regressed")
                        ui_signals.append(counts)
                    # sample_s=180 can still be the startup snapshot. Wait until
                    # both roles have advanced and never bridge a missing count.
                    if min(phases) > 180:
                        status = row["status"]
                        if {"polls", "reports", "frame"} <= status.keys():
                            digits = tuple(int(status[k]) for k in ("polls", "reports", "frame"))
                            if any(n < 0 or n > 0xffffffff for n in digits):
                                raise ValueError("counter out of range")
                            scans.append((first, *digits))
                        else:
                            missing_counts = True
                    latest = phases
                    cycles += 1
                    elapsed = first - start
                elif start is not None:
                    raise ValueError("UI census regressed")
            elif start is not None:
                raise ValueError("incomplete resident cycle")
            row = {}
        if name not in required | {"status", "faults"} or len(fields) == 1:
            continue
        if name in row or (name != "status" and "status" not in row):
            raise ValueError("repeated or ungrouped USB sample")
        values = dict(token.split("=", 1) for token in fields[1:])
        now = int(values["uptime_ms"])
        if previous is not None and (now < previous or (start is not None and now-previous > 15000)):
            raise ValueError("clock regression or interrupted USB session")
        previous = now
        row[name] = values
    if start is None or cycles < 3 or elapsed < 90000:
        raise ValueError("need 90 continuous seconds of USB evidence after the startup census")
    advanced = min(b-a for a, b in zip(initial, latest))
    if advanced < 80:
        raise ValueError("need recurring SpringBoard and backboardd samples")
    summary = f"USB live {elapsed} ms, UI sampling advanced {advanced} s, {cycles} cycles, VST={identity[0]}"
    if dedicated_no_log:
        summary += f", no retained log (ring={identity[-1]})"
    if len(ui_signals) == cycles:
        (t0, f0), (t1, f1) = ui_signals[0], ui_signals[-1]
        summary += (f"\nUSB apptrap={t0}->{t1} appfault={f0}->{f1}"
                    " (resident exit counts require patch 0067)")
    else:
        summary += "\napplication fault counters incomplete"
    return summary + "\n" + scan_report([] if missing_counts else scans)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("watch_log", type=Path)
    parser.add_argument("--cache-log", type=Path, help="separate post-window G720 --cache client output")
    parser.add_argument("--layer-log", type=Path, help="standalone --layer output including MALI_RC")
    parser.add_argument("--dedicated-no-log", action="store_true",
                        help="require dedicated Data and unavailable pmsg on a fresh B selection")
    args = parser.parse_args()
    try:
        raw = args.watch_log.read_bytes()
        encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        report = check(raw.decode(encoding).splitlines(), dedicated_no_log=args.dedicated_no_log)
        if args.cache_log:
            from check_compute_regions import verify_client
            from check_mali_resident import read_client_log
            waits = verify_client(read_client_log(args.cache_log), "cache")
            report += f"\nG720 client only: two markers and six plane checks, wait_us={waits}"
        if args.layer_log:
            from check_compute_backend import layer_client
            from check_mali_resident import read_client_log
            wait = layer_client(read_client_log(args.layer_log))
            report += f"\nG720 offscreen layer 90x89 and full-plane audit passed, wait_us={wait}"
        print(report)
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
