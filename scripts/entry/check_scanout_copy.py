# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare differential scanout copies in the first 48 real display swaps."""
import argparse
from pathlib import Path
from statistics import median

from boot_trace import EVENT, START, decode


def require(ok, what):
    if not ok:
        raise ValueError(what)


def compare(raw):
    starts = list(START.finditer(raw))
    require(len(starts) == 1 and starts[0][1] == b"F44", "expected one F44 boot")
    require(next(decode(raw)).endswith("crc=ok trailing=0"), "invalid reset record")
    tags = (b"MDIRTY", b"MDCOMP", b"MCOMMIT")
    rows = []
    for tag, body in EVENT.findall(raw[starts[0].end():]):
        if tag in tags:
            stamp, seq, a, b = (int(word, 16) for word in body.split())
            if tag != b"MCOMMIT" or seq <= 48:
                rows.append((tag, seq, a, b, stamp))
    require(len(rows) == 48*3, "incomplete or duplicate scanout trace")
    frames = []
    last = 0
    for i in range(48):
        block = rows[3*i:3*i+3]
        require([r[:2] for r in block] == [(t, i+1) for t in tags], f"frame {i+1} out of order")
        (_, _, written, elapsed, _), (_, _, fast, eligible, _), (_, _, ink, pulse, stamp) = block
        require(fast == int(i >= 4 and i % 4 in (1, 2)) and eligible == int(i > 0),
                f"unexpected path or history at frame {i+1}")
        require(0 <= written <= 1220*2712*4 and written % 16 == 0 and elapsed > 0,
                f"invalid dirty extent or duration at frame {i+1}")
        require(i or written == 1220*2712*4, "first frame must refresh both layers")
        require(0 < ink <= 1220*2712 and pulse == 3, f"blank or partial frame {i+1}")
        gap = (stamp-last) & 0xffffffff
        require(0 < stamp <= 0xffffffff and (not i or 0 < gap < (1 << 31)),
                f"bad commit clock at frame {i+1}")
        last = stamp
        if i >= 4:
            frames.append((fast, elapsed, written, gap))
    return frames


def report(frames):
    lines = []
    for mode, name in enumerate(("original", "quick")):
        rows = [row[1:] for row in frames if row[0] == mode]
        copy, written, gap = map(median, zip(*rows))
        lines.append(f"{name} n={len(rows)} median_us={copy:g} median_bytes_per_layer={written:g} "
                     f"median_commit_gap_us={gap:g} max_us={max(row[0] for row in rows)}")
    # Within each four-frame block subtract mean(B) from mean(A).
    gains = []
    for i in range(0, 44, 4):
        a, b, c, d = [row[1] for row in frames[i:i+4]]
        gains.append((a+d-b-c)/2)
    lines.append(f"blocks={len(gains)} quick_wins={sum(g > 0 for g in gains)} "
                 f"median_saved_us={median(gains):g}")
    return lines


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    args = parser.parse_args()
    try:
        print("\n".join(report(compare(args.pmsg.read_bytes()))))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
