"""Check a fixed 12 GiB board high-window handoff against one retained F44-family boot."""
import argparse
from pathlib import Path

import boot_trace
from window_profiles import PROFILES
from strict_fileset import require

MIB = 1 << 20
# RothkoWindow.h exports two ranges. DarwinBoot leaves the DRAMC gap alone.
GAP, RESUME = 0x1be000000, 0x1c2000000


def check_sweep(rows, start, end):
    names = ["RAMBEGIN", "RAMCHECK", "RAMBANK", "RAMEND"]
    require([name for name, _ in rows] == names, "missing, repeated or unordered sweep records")
    begin, counts, banks, done = (fields for _, fields in rows)
    target, reserve = 5 << 18, 1536 << 8
    require(done["fault"] == 0, f'RAM sweep stopped with fault {done["fault"]}')
    require(begin["target"] == target and begin["start_us"] > 0 and
            counts == dict(acquired=target, written=target, checked=target),
            "incomplete 5 GiB sweep")
    first, second = banks["first"], banks["second"]
    require(first + second == target and
            0 <= first <= (GAP - start) // 4096 and
            0 <= second <= (end - RESUME) // 4096, "impossible page counts")
    limit = (end - start - (RESUME - GAP)) // 4096
    low = banks["min_free"]
    require(reserve <= low <= limit - target and
            low + target * 9 // 10 <= begin["free_pages"] <= limit and
            low + target * 9 // 10 <= done["free_pages"] <= limit and done["elapsed_us"] > 0,
            "invalid free-page floor or insufficient recovery")
    return (f' sweep=5120 MiB banks={first}+{second} pages min_free={low} '
            f'recovered={done["free_pages"]} elapsed_us={done["elapsed_us"]}')


def check(raw, window_mib=2560, sweep=False):
    require(window_mib in PROFILES, "unexpected high window")
    profile = PROFILES[window_mib]
    require(len(list(boot_trace.START.finditer(raw))) == 1, "expected one boot")
    rows = iter(boot_trace.decode(raw))
    reset = next(rows)
    require(reset.startswith("RESET ") and reset.endswith("crc=ok trailing=0"),
            "missing or nonterminal reset CRC")
    require(next(rows).startswith("F44 media "), "unexpected boot family")
    events = {"EFISPAN": [], "EFIHOLE": [], "MEMORY": []}
    pressure = []
    for line in rows:
        name, *fields = line.split()
        if sweep and name in ("RAMBEGIN", "RAMCHECK", "RAMBANK", "RAMEND"):
            pressure.append((name, dict((k, int(v, 0)) for k, v in
                                        (item.split("=") for item in fields))))
        if name in events:
            events[name].append(dict((k, int(v, 0)) for k, v in
                                     (item.split("=") for item in fields)))
    require(len(events["EFISPAN"]) == 1, "expected one measured span")
    span = events["EFISPAN"][0]
    start, size = span["base"], span["bytes"]
    end = start + size
    require(span["measured"] == 1 and size == window_mib * MIB and
            start % 4096 == 0 and profile.floor <= start <= profile.floor + 32 * MIB and
            start < GAP < RESUME < end <= profile.limit,
            "unexpected placement or window size")
    require(events["EFIHOLE"] == [dict(index=0, base=GAP, bytes=RESUME-GAP)],
            "unexpected firmware exclusion list")
    owned = (GAP - start) + (end - RESUME)
    samples = events["MEMORY"]
    require(samples and samples[0]["call"] == 1 and
            all(s["max_bytes"] == owned for s in samples),
            "missing first sample or inconsistent XNU maximum")
    extra = ""
    if sweep:
        require(window_mib == 7744, "sweep requires 7744 MiB span")
        extra = check_sweep(pressure, start, end)
    return f"span=[{start:#x},{end:#x}) excluded={(RESUME-GAP)//MIB} MiB " \
           f"max={owned//MIB} MiB samples={len(samples)}{extra}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("--window-mib", type=int, choices=PROFILES, default=2560)
    parser.add_argument("--sweep", action="store_true", help="also require a complete 5 GiB lab run")
    args = parser.parse_args()
    print(check(args.pmsg.read_bytes(), args.window_mib, args.sweep))
