# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check continuous USB replies after the F46dx 180 s final UI census."""
import argparse
from pathlib import Path


def check(lines):
    required = {"boot", "data", "progress", "ioerrors", "spring", "backboard"}
    previous = start = identity = None
    cycles = elapsed = 0
    row = {}
    for line in [*lines, "status"]:
        fields = line.split()
        if not fields:
            continue
        name = fields[0]
        if name == "status":
            if required <= row.keys():
                ui = [row[n] for n in ("spring", "backboard")]
                if all(p["sample_s"] == "180" for p in ui):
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
                        raise ValueError("inconsistent final census or Data mode")
                    identity = current
                    first = int(row["status"]["uptime_ms"])
                    last = max(int(p["uptime_ms"]) for p in row.values())
                    if first < 180000 or last - first > 10000:
                        raise ValueError("invalid census timing")
                    if start is None:
                        start = last
                    cycles += 1
                    elapsed = first - start
                elif start is not None:
                    raise ValueError("final UI census changed")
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
        raise ValueError("need 90 continuous seconds of USB evidence after both final UI samples")
    return f"USB live {elapsed} ms after final census, {cycles} complete samples, VST={identity[0]}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("watch_log", type=Path)
    args = parser.parse_args()
    try:
        raw = args.watch_log.read_bytes()
        encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        print(check(raw.decode(encoding).splitlines()))
    except (ValueError, OSError, KeyError) as exc:
        parser.error(str(exc))
