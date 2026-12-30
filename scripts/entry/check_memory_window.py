"""Check a fixed 12 GiB board high-window handoff against one retained F44-family boot."""
import argparse
from pathlib import Path

import boot_trace
from strict_fileset import require

MIB = 1 << 20
SPANS = {2560: 0x220000000, 2816: 0x220000000, 4160: 0x274000000, 6208: 0x2f4000000}

# RothkoWindow.h exports two ranges. DarwinBoot leaves the DRAMC gap alone.
FLOOR = 0x16c000000
GAP, RESUME = 0x1be000000, 0x1c2000000


def check(raw, window_mib=2560):
    require(window_mib in SPANS, "unexpected high window")
    require(len(list(boot_trace.START.finditer(raw))) == 1, "expected one boot")
    rows = iter(boot_trace.decode(raw))
    reset = next(rows)
    require(reset.startswith("RESET ") and reset.endswith("crc=ok trailing=0"),
            "missing or nonterminal reset CRC")
    require(next(rows).startswith("F44 media "), "unexpected boot family")
    events = {"EFISPAN": [], "EFIHOLE": [], "MEMORY": []}
    for line in rows:
        name, *fields = line.split()
        if name in events:
            events[name].append(dict((k, int(v, 0)) for k, v in
                                     (item.split("=") for item in fields)))
    require(len(events["EFISPAN"]) == 1, "expected one measured span")
    span = events["EFISPAN"][0]
    start, size = span["base"], span["bytes"]
    end = start + size
    require(span["measured"] == 1 and size == window_mib * MIB and
            start % 4096 == 0 and FLOOR <= start <= FLOOR + 32 * MIB and
            start < GAP < RESUME < end <= SPANS[window_mib],
            "unexpected placement or window size")
    require(events["EFIHOLE"] == [dict(index=0, base=GAP, bytes=RESUME-GAP)],
            "unexpected firmware exclusion list")
    owned = (GAP - start) + (end - RESUME)
    samples = events["MEMORY"]
    require(samples and samples[0]["call"] == 1 and
            all(s["max_bytes"] == owned for s in samples),
            "missing first sample or inconsistent XNU maximum")
    return f"span=[{start:#x},{end:#x}) excluded={(RESUME-GAP)//MIB} MiB " \
           f"max={owned//MIB} MiB samples={len(samples)}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    parser.add_argument("--window-mib", type=int, choices=SPANS, default=2560)
    args = parser.parse_args()
    print(check(args.pmsg.read_bytes(), args.window_mib))
