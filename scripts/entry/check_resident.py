# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check USB continuity and recurring UI service samples after 180 s."""
import argparse
from pathlib import Path


def check(lines):
    required = {"boot", "data", "progress", "ioerrors", "spring", "backboard"}
    previous = start = identity = None
    cycles = elapsed = 0
    progress_at = [None, None]
    initial = latest = None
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
                    current = (data["vst"], *pids)
                    if (boot["tries"] != "5" or boot["armed"] != "5" or boot["wdt_ready"] != "1"
                            or boot["ring"] != "0" or min(pids) < 2 or pids[0] == pids[1]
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
                    latest = phases
                    cycles += 1
                    elapsed = first - start
                elif start is not None:
                    raise ValueError("UI census regressed")
            elif start is not None:
                raise ValueError("incomplete resident cycle")
            row = {}
        if name not in required | {"status"} or len(fields) == 1:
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
    return f"USB live {elapsed} ms, UI sampling advanced {advanced} s, {cycles} cycles, VST={identity[0]}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("watch_log", type=Path)
    parser.add_argument("--cache-log", type=Path, help="separate post-window G720 --cache client output")
    args = parser.parse_args()
    try:
        raw = args.watch_log.read_bytes()
        encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        report = check(raw.decode(encoding).splitlines())
        if args.cache_log:
            from check_compute_regions import verify_client
            from check_mali_resident import read_client_log
            waits = verify_client(read_client_log(args.cache_log), "cache")
            report += f"\nG720 client only: two markers and six plane checks, wait_us={waits}"
        print(report)
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
