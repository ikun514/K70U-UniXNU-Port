# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check one-shot or consecutive blends of privately retained IOSurface crops."""
import argparse
from pathlib import Path

from check_offscreen import START, GPU_TAGS, check_fence, check_power, decode, timing


def stream_range(events, over=False, band=False, count=3, ramp=False):
    size = 14640 if band else 384 if over else 768
    names = [name for name, _ in events]
    if count==24 and ("GCORES" not in names or "GWORK" not in names):
        raise ValueError("missing recycled stream measurements")
    if "GCORES" in names:
        if (not band or [n for n in names if n in ("GSTREAM","GCORES","GFENCE")] !=
                ["GSTREAM","GCORES","GFENCE"]):
            raise ValueError("unexpected shader core sample")
        cores = events[names.index("GCORES")][1]
        seen, peak = cores["ready_union"], cores["ready_peak"]
        if (cores["limit"] not in (1,12) or not peak or peak & ~seen or seen & ~0x7700bb):
            raise ValueError("invalid shader-ready masks")
    if "GWORK" in names:
        work = [(name, data) for name, data in events if name in ("GSOURCE", "GWORK", "GSTEP")]
        if [name for name,_ in work] != ["GSOURCE", "GWORK", "GSTEP"]*count:
            raise ValueError("incomplete dispatch timing")
        for i in range(count):
            src, timed, step = (row for _, row in work[3*i:3*i+3])
            if (src["sequence"] != timed["sequence"] or timed["sequence"] != step["sequence"]
                    or timed["submit_to_sync_us"] < 0 or timed["flush_check_us"] < 0
                    or timed["submit_to_sync_us"] + timed["flush_check_us"] >= 1000000):
                raise ValueError("invalid per-swap dispatch timing")
    if over:
        stages = [(name, data) for name, data in events if name in ("GBLEND","GOVER","GWAIT")]
        if [name for name, _ in stages] != ["GBLEND", "GOVER", "GWAIT"]*count:
            raise ValueError("expected consecutive verified source-over stages")
        for i in range(count):
            blend, layer, wait = (data for _, data in stages[3*i:3*i+3])
            if (layer["sequence"] != blend["sequence"] or wait["sequence"] != layer["sequence"]
                    or layer["alpha"] != (222+i if ramp and i>=3 else 96+64*min(i,2)) or not 0 <= layer["changed"] <= size
                    or (not i and not layer["changed"])):
                raise ValueError("invalid source-over opacity or changed pixel count")
    elif "GOVER" in names:
        raise ValueError("source-over capture requires --over")
    # Exclude unrelated ordinary swaps before and after the selected frames.
    keys = "GSOURCE GSTEP GBLEND GWAIT GTILE GSCAN".split()
    tail = "GSTREAM GFENCE GAPPEND GFIRST GQUEUE GRESULT GPRE GRESET GASEND GQUIET".split()
    if ("GPIXEL" in names or [n for n in names if n in keys] != keys*count or
            [n for n in names if n in keys[:3]+tail] != keys[:3]*count+tail):
        raise ValueError("stream dispatches or final shutdown missing or reordered")
    summary = events[names.index("GSTREAM")][1]
    if (summary["completed"] != count or summary["reason"] or not 0 < summary["elapsed_us"] < (450000 if count==3 else 4000000) or
            events[names.index("GFIRST")][1] != dict(extract=168, marker=0x4b37305543534630, sync=1) or
            events[names.index("GQUEUE")][1] != dict(extract=256*count+224, terminated=1, phase=6) or
            events[names.index("GRESULT")][1] != dict(marker=0x4b37305543534631, sync=count, guards=0xffffff)):
        raise ValueError("stream duration, queue termination or final readback failed")
    path = [(n, row) for n, row in events if n in keys or n in ("MSWAP", "MQUEUE", "MCOMMIT")]
    pos = next(i for i, (n, _) in enumerate(path) if n == "GSOURCE")
    first = path[pos][1]["sequence"]
    if pos < 2 or not 1 <= first <= 49-count:
        raise ValueError("stream outside display sampling window")
    last_time = 0
    for i in range(count):
        seq = first+i
        part = path[pos-2+9*i:pos+7+9*i]
        if [n for n, _ in part] != ["MSWAP","MQUEUE",*keys[:-1],"MCOMMIT","GSCAN"]:
            raise ValueError("missing consecutive surface swap")
        swap, queue, src, step, blend, wait, tile, frame, scan = [v for _,v in part]
        if (swap["check"] or swap["format"] != 0x42475241 or queue["layers"] != 1 or
                queue["validated"] != 1 or src["sequence"] != seq or src["bound"] != 1 or
                not (0 if over and i else 1) <= src["visible"] <= size or
                step != dict(sequence=seq, extract=480+256*i, count=i+1) or
                blend != dict(sequence=seq, rows=0xffffff, guards=0xffffff) or
                wait["sequence"] != seq or wait["flags"] != 3 or not 0 <= wait["elapsed_us"] < 32000 or
                tile != dict(sequence=seq, primary=size, packed=size) or
                frame["sequence"] != seq or not frame["nonblack"] or frame["pulse"] != 3 or
                frame.get("us32",0) <= last_time or scan != dict(sequence=seq, mask=1, complete=1)):
            raise ValueError(f"stream swap {seq} lacks a matched dispatch and retirement")
        last_time = frame["us32"]
    return first, first+count-1


def records(raw, stream=False, over=False, band=False, recycle=False, ramp=False):
    if ramp and not recycle:
        raise ValueError("--ramp requires --recycle")
    if recycle and not band:
        raise ValueError("--recycle requires --band")
    count = 24 if recycle else 3
    if band and not over:
        raise ValueError("--band requires --over")
    if over and not stream:
        raise ValueError("--over requires --stream")
    usb = raw.startswith(b"GPU1")
    rows = list(decode(raw))
    if not rows or not rows[0].endswith("crc=ok trailing=0") or (
            not usb and (len(START.findall(raw)) != 1 or not rows[0].startswith("RESET "))):
        raise ValueError("expected a single sealed capture")
    check_fence(raw, append=True)
    check_power(raw, "released", stream=stream, swaps=count)
    selected = [line for line in rows if line.split()[0] in GPU_TAGS]
    events = [(line.split()[0], {k: int(v, 0) for k,v in (item.split("=") for item in line.split()[1:])})
              for line in selected]
    if stream:
        return selected, *stream_range(events, over, band, count, ramp)
    names = [name for name, _ in events]
    if "GWORK" in names or "GSTREAM" in names or "GSTEP" in names or "GOVER" in names:
        raise ValueError("use --stream for multi-frame captures")
    required = "GSOURCE GFENCE GAPPEND GFIRST GQUEUE GRESULT GBLEND GQUIET GWAIT GTILE GSCAN".split()
    if "GPIXEL" in names or [name for name in names if name in required] != required:
        raise ValueError("unexpected pixel data or missing, repeated or reordered surface events")

    def row(name):
        return events[names.index(name)][1]

    src = row("GSOURCE")
    seq = src["sequence"]
    if not 1 <= seq <= 48 or not 1 <= src["visible"] <= 768 or src["bound"] != 1:
        raise ValueError("no visible crop bound")
    if (row("GFIRST") != dict(extract=168, marker=0x4b37305543534630, sync=1) or
            row("GQUEUE") != dict(extract=480, terminated=1, phase=6) or
            row("GRESULT") != dict(marker=0x4b37305543534631, sync=1, guards=0xffffff) or
            row("GBLEND") != dict(sequence=seq, rows=0xffffff, guards=0xffffff)):
        raise ValueError("live blend, dispatch or bounds failed")
    tile = row("GTILE")
    dst = tile["sequence"]
    wait = row("GWAIT")
    if (wait["sequence"] != seq or wait["flags"] != 3 or not 0 <= wait["elapsed_us"] < 32000 or
            names.index("GWAIT") != names.index("GTILE") - 1 or
            events[names.index("GWAIT")-1] != ("GREF", dict(step=40, power=1, active=1))):
        raise ValueError("missing same-frame completion after reset or expired source")
    if dst != seq or (tile["primary"], tile["packed"]) != (768, 768):
        raise ValueError("expected 1:1 scanout on both copies")
    path = [(name, data) for name,data in events if name in ("MSWAP","MQUEUE","GTILE","MCOMMIT","GSCAN")]
    i = next(i for i, (name, _) in enumerate(path) if name == "GTILE")
    group = path[i-2:i+3]
    if [name for name, _ in group] != ["MSWAP","MQUEUE","GTILE","MCOMMIT","GSCAN"]:
        raise ValueError("missing surface submission")
    swap, queue, _, frame, retired = [data for _,data in group]
    if (swap["check"] or swap["format"] != 0x42475241 or queue["layers"] != 1 or
            queue["validated"] != 1 or frame["sequence"] != dst or not frame["nonblack"] or
            frame["pulse"] != 3 or not frame.get("us32") or
            retired != dict(sequence=dst, mask=1, complete=1)):
        raise ValueError("surface or display acknowledgement failed")
    return selected, seq, dst


def history(raw, first, last):
    """Validate post-overlay snapshots against their own swaps."""
    from collections import defaultdict
    from window_summary import damage_summary
    if raw.startswith(b"GPU1") or last-first not in (2,23):
        raise ValueError("band history requires a PMSG stream")
    rows = defaultdict(list)
    tags = ("MDIRTY","GTILE","MBLIT","MBAND","MCOMMIT","GSCAN")
    events = []
    for line in decode(raw):
        name, _, fields = line.partition(" ")
        if name not in tags:
            continue
        data = dict(item.split("=",1) for item in fields.split())
        rows[name].append(data)
        seq = int(data["sequence"])
        if first<=seq<=last or name in ("MBAND","MBLIT"):
            events.append((seq,name))
    path = [t for t in tags if t!="MBLIT" or rows["MBLIT"] or last-first==23]
    if events!=[(i,t) for i in range(first,last+1) for t in path]:
        raise ValueError("missing or reordered band history")
    summary = list(damage_summary(rows))
    if not summary or not summary[-1].startswith("MDIRTY samples=48 "):
        raise ValueError("invalid post-band damage history")
    for i,r in enumerate(rows["MBLIT"],first):
        blit, patch = int(r["copies_and_readback_us"]), int(r["history_us"])
        if not 0 < blit < 1000000 or not 0 <= patch < 1000000:
            raise ValueError("invalid band copy timing")
        summary.append(f"MBLIT sequence={i} copies_and_readback_us={blit} history_us={patch}")
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--match-usb", type=Path)
    parser.add_argument("--recycle", action="store_true", help="require 24 consecutive band swaps")
    parser.add_argument("--ramp", action="store_true", help="require unique foreground alpha on recycled swaps")
    parser.add_argument("--stream", action="store_true", help="require all swaps on one CSG")
    parser.add_argument("--band", action="store_true", help="require 1220x12 output on each swap")
    parser.add_argument("--over", action="store_true", help="verify a premultiplied crossfade")
    parser.add_argument("--core-limit", type=int, choices=(1,12), help="require the recorded compute request")
    parser.add_argument("--history", action="store_true", help="require all retained band updates in PMSG")
    parser.add_argument("--work", action="store_true", help="require all timed dispatches")
    args = parser.parse_args()
    raw = args.capture.read_bytes()
    rows, src, dst = records(raw, args.stream, args.over, args.band, args.recycle, args.ramp)
    if args.core_limit and (not args.band or not any(
            line.startswith(f"GCORES limit={args.core_limit} ") for line in rows)):
        raise ValueError("missing or different compute core request")
    if args.work and not any(line.startswith("GWORK ") for line in rows):
        raise ValueError("missing per-swap dispatch timing")
    if args.history:
        if not args.band:
            raise ValueError("--history requires --band")
        for line in history(raw,src,dst):
            print(line)
    if args.match_usb:
        usb = args.match_usb.read_bytes()
        if raw.startswith(b"GPU1") or not usb.startswith(b"GPU1"):
            raise ValueError("expected pmsg and USB")
        other, _, _ = records(usb, args.stream, args.over, args.band, args.recycle, args.ramp)
        if other[-1] != "GREF step=34 power=0 active=0" or rows[:len(other)] != other:
            raise ValueError("USB prefix differs or lacks power release")
        print(f"All {len(other)} GPU and display events through POWER_OFF match USB")
    pixels = 14640 if args.band else 384
    checked = f"{pixels} output pixels, {pixels} preserved source pixels" if args.over else "768 checked pixels"
    print(f"IOSurface swaps {src}..{dst}, {checked} and 48 guards each, both copies, GPUEB released")
    for line in rows:
        if line.startswith(("GWAIT ", "GSTREAM ", "GOVER ", "GWORK ", "GCORES ")):
            print(line)
    print(timing(raw))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as exc:
        raise SystemExit(str(exc))
