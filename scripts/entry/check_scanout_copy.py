# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare differential scanout copies in the first 48 real display swaps."""
import argparse
from pathlib import Path
from statistics import median

from boot_trace import EVENT, START, decode


def require(ok, what):
    if not ok:
        raise ValueError(what)


def scanout_events(raw, tags):
    starts = list(START.finditer(raw))
    require(len(starts) == 1 and starts[0][1] == b"F44", "expected one F44 boot")
    require(next(decode(raw)).endswith("crc=ok trailing=0"), "invalid reset record")
    rows = []
    for tag, body in EVENT.findall(raw[starts[0].end():]):
        if tag in tags:
            stamp, seq, a, b = (int(word, 16) for word in body.split())
            if tag != b"MCOMMIT" or seq <= 48:
                rows.append((tag, seq, a, b, stamp))
    require(len(rows) == 48*len(tags), "incomplete or duplicate scanout trace")
    return rows


def measured_frames(raw, tags):
    rows = scanout_events(raw, tags)
    last = None
    for i in range(48):
        block = rows[i*len(tags):(i+1)*len(tags)]
        require([r[:2] for r in block] == [(t, i+1) for t in tags], f"frame {i+1} out of order")
        (_, _, written, elapsed, _), (_, _, ink, pulse, stamp) = block[:2]
        require(0 <= written <= 1220*2712*4 and written % 16 == 0 and elapsed > 0,
                f"invalid dirty extent or duration at frame {i+1}")
        require(i or written == 1220*2712*4, "first frame must refresh both layers")
        require(0 < ink <= 1220*2712 and pulse == 3, f"blank or partial frame {i+1}")
        gap = (stamp-last) & 0xffffffff if last is not None else None
        require(0 < stamp <= 0xffffffff and (gap is None or 0 < elapsed <= gap < (1 << 31)),
                f"bad commit clock at frame {i+1}")
        yield elapsed, written, gap, block
        last = stamp


def steady_report(raw):
    """Describe delivery without inferring map hits or rendering frame rate."""
    frames = list(measured_frames(raw, (b"MDIRTY", b"MCOMMIT")))
    yield f"first copy_us={frames[0][0]} bytes_per_layer={frames[0][1]}"
    elapsed, written, gaps, _ = zip(*frames[1:])
    yield (f"next n={len(gaps)} copy_us={median(elapsed):g} bytes_per_layer={median(written):g} "
           f"commit_gap_us={median(gaps):g} max_copy_us={max(elapsed)} max_gap_us={max(gaps)}")


def measure_maps(raw):
    """Return the complete per-frame timings, including cold maps and evictions."""
    tags = (b"MDIRTY", b"MCOMMIT", b"MMAPIO")
    frames = []
    for elapsed, written, gap, block in measured_frames(raw, tags):
        _, seq, mode, packed, _ = block[2]
        require(mode in ((1, 2) if 13 <= seq <= 36 else (0,)), f"unexpected policy at frame {seq}")
        require(seq != 13 or mode == 1, "first map must be cold")
        acquire, release = packed >> 32, packed & 0xffffffff
        require(max(acquire, release) < (1 << 31), "invalid mapping duration")
        frames.append((mode, acquire, elapsed, release, written, gap))
    return frames


def map_report(frames):
    groups = (("before", frames[1:12]), ("keep", frames[12:36]), ("after", frames[36:]),
              ("reused", [r for r in frames if r[0] == 2]))
    for name, rows in groups:
        if not rows:
            yield f"{name} n=0"
            continue
        _, acquire, elapsed, release, written, gap = map(median, zip(*rows))
        total = median(r[1]+r[2]+r[3] for r in rows)
        yield (f"{name} n={len(rows)} map_us={acquire:g} copy_us={elapsed:g} release_us={release:g} "
               f"sum_us={total:g} bytes_per_layer={written:g} commit_gap_us={gap:g}")


def compare(raw):
    tags = (b"MDIRTY", b"MDCOMP", b"MCOMMIT")
    rows = scanout_events(raw, tags)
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
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--steady", action="store_true", help="measure the first frame and following 47 swaps")
    mode.add_argument("--maps", action="store_true", help="compare IOKit map retention in frames 13-36")
    args = parser.parse_args()
    try:
        raw = args.pmsg.read_bytes()
        if args.steady:
            lines = steady_report(raw)
        elif args.maps:
            lines = map_report(measure_maps(raw))
        else:
            lines = report(compare(raw))
        print("\n".join(lines))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
