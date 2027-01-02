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


SPLIT = re.compile(EVENT.pattern.replace("MSCAN", "MSCMP"))
PATTERNS = ("early_only", "history_only", "late_only", "all_different", "preview_history",
            "early_missing", "preview_missing")


def audit(lines, home=None, require_split=False, map_pairs=False):
    previous = stamp = 0
    history = preview = unavailable = pairs = half = total = 0
    groups = Counter()
    scans, splits = {}, {}
    counts = Counter()
    if home is not None and not (len(home) == 2 and 0 < home[0] <= home[1]):
        raise ValueError("expected an inclusive Home frame range")

    if map_pairs:
        if home is None:
            raise ValueError("map pairs require a confirmed Home interval")
        require_split = True

    def add_split(seq, value):
        raw = scans[seq]
        if (value >= 128 or (value & 32 and value & 15) or
                (value & 64 and value & 16) or bool(value & 64) != bool(raw & (1 << 17))):
            raise ValueError("invalid MSCMP flags")
        if not value & 32 and bool(value & 14) != bool(raw & (1 << 15)):
            raise ValueError("MSCMP contradicts source vs history")
        if not raw & (1 << 15) and bool(value & 16) != bool(raw & (1 << 16)):
            raise ValueError("MSCMP contradicts preview")
        splits[seq] = value
        for bit, name in enumerate(PATTERNS):
            counts[name] += bool(value & (1 << bit))

    packed = None
    for line in lines:
        if "K70U MSCMP" in line:
            match = SPLIT.fullmatch(line.strip())
            if not match:
                raise ValueError("malformed MSCMP record")
            seq, value, ms = map(int, match.groups())
            if not seq or seq != previous or seq in splits or not stamp <= ms < 2**32:
                raise ValueError("unpaired or out-of-order MSCMP")
            add_split(seq, value)
            stamp = ms
            continue
        if "K70U MSCAN" not in line:
            continue
        match = EVENT.fullmatch(line.strip())
        if not match:
            raise ValueError("malformed MSCAN record")
        word, flags, ms = map(int, match.groups())
        # Bit 19 distinguishes a single-packet sample from older raw
        # sequence numbers. Never combine both formats in one boot.
        if word >= 4096 and word >> 19 != 1:
            raise ValueError("invalid packed frame")
        if packed is not None and packed != (word >= 4096):
            raise ValueError("mixed MSCAN encodings")
        packed = word >= 4096
        seq = word & 4095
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
        scans[seq] = flags
        if packed:
            add_split(seq, (word >> 12) & 127)
        previous, stamp = seq, ms
    if not total or total == unavailable:
        raise ValueError("no same-frame comparison available")
    if home and not groups:
        raise ValueError("no same-frame samples in Home range")
    detail = ""
    if splits or require_split:
        if len(splits) != total:
            raise ValueError(f"incomplete MSCMP coverage {len(splits)}/{total}")
        detail = " " + " ".join(f"{name}={counts[name]}" for name in PATTERNS)
        if require_split and counts["early_missing"]:
            raise ValueError("missing early source samples" + detail)
    if history or preview or counts["early_only"]:
        raise ValueError(f"mismatched frames history={history} preview={preview} unavailable={unavailable}" + detail)
    result = [f"sampled={total} RGhA={half} BGRA={total-half} adjacent={pairs} "
            f"preview_checked={total-unavailable} unavailable={unavailable}" + detail] + [
        f"map={label or 'unknown'} parity={parity} lit_mask={mask:#06x} green={green} samples={n}"
        for (label, parity, mask, green), n in sorted(groups.items())
    ]
    if map_pairs:
        # Compare the even and following odd frame from one sampling period.
        # Do not bridge missing records or treat occupancy as icon identity.
        pairs_by_map = Counter()
        for seq, a in scans.items():
            if seq % 2 or not home[0] <= seq < home[1] or seq + 1 not in scans:
                continue
            b = scans[seq + 1]
            first, second = a >> 19, b >> 19
            if (not first or not second or first == second or (a | b) & (1 << 17)
                    or (a ^ b) & (1 << 18)):
                continue
            pairs_by_map[first, second, a & 0x3fff, b & 0x3fff] += 1
        if not pairs_by_map:
            raise ValueError("no adjacent even/odd samples on distinct known maps")
        for (first, second, a, b), count in sorted(pairs_by_map.items()):
            result.append(f"even_map={first} odd_map={second} even_lit={a:#06x} odd_lit={b:#06x} "
                          f"lit_xor={a ^ b:#06x} pairs={count}")
    return result


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("acm", type=Path)
    cli.add_argument("--home", type=int, nargs=2, metavar=("FIRST", "LAST"))
    cli.add_argument("--require-split", action="store_true",
                     help="require paired early-source comparisons for every sample")
    cli.add_argument("--map-pairs", action="store_true",
                     help="group adjacent even and odd Home samples on different maps, require split data")
    args = cli.parse_args()
    try:
        data = args.acm.read_bytes()
        encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        print(*audit(data.decode(encoding).splitlines(), args.home, args.require_split, args.map_pairs), sep="\n")
    except (ValueError, OSError) as exc:
        cli.error(str(exc))
