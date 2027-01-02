# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check same-frame MSCAN comparisons from one timed Metal boot.

Only interpret occupancy or the green strip in a visually confirmed Home
interval. Labels refer to retained mappings and expire on eviction.
"""
import argparse
from collections import Counter
from pathlib import Path
import re

EVENT = re.compile(r"(?:\d+(?:[.,]\d+)? )?K70U MSCAN (\d{10}) (\d{10}) (\d{10})")


def audit(lines, home=None):
    previous = stamp = 0
    history = preview = unavailable = pairs = half = total = 0
    groups = Counter()
    if home is not None and not (len(home) == 2 and 0 < home[0] <= home[1]):
        raise ValueError("expected an inclusive Home frame range")
    for line in lines:
        if "K70U MSCAN" not in line:
            continue
        match = EVENT.fullmatch(line.strip())
        if not match:
            raise ValueError("malformed MSCAN record")
        seq, flags, ms = map(int, match.groups())
        if not previous < seq < 4096 or not stamp <= ms < 2**32:
            raise ValueError("out-of-order or out-of-range sample")
        if seq > 8 and seq % 16 > 1:
            raise ValueError("unexpected frame for the fixed sampling schedule")
        if flags >= 2**31 or ((flags >> 16) & 3) == 3:
            raise ValueError("invalid comparison flags")
        total += 1
        half += (flags >> 18) & 1
        history += (flags >> 15) & 1
        preview += (flags >> 16) & 1
        unavailable += (flags >> 17) & 1
        if previous and seq == previous + 1:
            pairs += 1
        if home and home[0] <= seq <= home[1] and not flags & (1 << 17):
            groups[flags >> 19, seq % 2, flags & 0x3fff, (flags >> 14) & 1] += 1
        previous, stamp = seq, ms
    if not total or total == unavailable:
        raise ValueError("no same-frame comparison available")
    if home and not groups:
        raise ValueError("no same-frame samples in Home range")
    if history or preview:
        raise ValueError(f"mismatched frames history={history} preview={preview} unavailable={unavailable}")
    return [f"sampled={total} RGhA={half} BGRA={total-half} adjacent={pairs} "
            f"preview_checked={total-unavailable} unavailable={unavailable}"] + [
        f"map={label or 'unknown'} parity={parity} lit_mask={mask:#06x} green={green} samples={n}"
        for (label, parity, mask, green), n in sorted(groups.items())
    ]


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("acm", type=Path)
    cli.add_argument("--home", type=int, nargs=2, metavar=("FIRST", "LAST"))
    args = cli.parse_args()
    try:
        data = args.acm.read_bytes()
        encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        print(*audit(data.decode(encoding).splitlines(), args.home), sep="\n")
    except (ValueError, OSError) as exc:
        cli.error(str(exc))
