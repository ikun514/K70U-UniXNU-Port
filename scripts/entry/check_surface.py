# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check a one-shot 1:1 blend using an opaque, privately retained IOSurface crop."""
import argparse
from pathlib import Path

from check_offscreen import START, GPU_TAGS, check_fence, check_power, decode, timing


def records(raw):
    usb = raw.startswith(b"GPU1")
    rows = list(decode(raw))
    if not rows or not rows[0].endswith("crc=ok trailing=0") or (
            not usb and (len(START.findall(raw)) != 1 or not rows[0].startswith("RESET "))):
        raise ValueError("expected a single sealed capture")
    check_fence(raw, append=True)
    check_power(raw, "released")
    selected = [line for line in rows if line.split()[0] in GPU_TAGS]
    events = [(line.split()[0], {k: int(v, 0) for k,v in (item.split("=") for item in line.split()[1:])})
              for line in selected]
    names = [name for name, _ in events]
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--match-usb", type=Path)
    args = parser.parse_args()
    raw = args.capture.read_bytes()
    rows, src, dst = records(raw)
    if args.match_usb:
        usb = args.match_usb.read_bytes()
        if raw.startswith(b"GPU1") or not usb.startswith(b"GPU1"):
            raise ValueError("expected pmsg and USB")
        other, _, _ = records(usb)
        if other[-1] != "GREF step=34 power=0 active=0" or rows[:len(other)] != other:
            raise ValueError("USB prefix differs or lacks power release")
        print(f"All {len(other)} GPU and display events through POWER_OFF match USB")
    print(f"IOSurface {src} to scanout {dst}, 768 device-checked pixels, 48 guards, both layers, GPUEB released")
    print(next(line for line in rows if line.startswith("GWAIT ")))
    print(timing(raw))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as exc:
        raise SystemExit(str(exc))
