# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay the 24B156 synthetic icon matrix independently of GPU completion."""
import argparse
from pathlib import Path
import re

from check_mali_resident import read_client_log, require

FORMATS = {
    "device-bgra8": (8, 32), "srgb-bgra8": (8, 32), "p3-bgra8": (8, 32),
    "linear-rgba16f": (16, 64), "p3-rgba16f": (16, 64),
    "gray8": (8, 8), "alpha8": (8, 8),
}
BITMAP = r"([0-9a-f]+) bpc=(\d+) bpp=(\d+)"


def verify(text):
    lines = iter(s.strip() for s in text.splitlines() if s.strip().startswith(
        ("format=", "wrapper=", "cases=", "ICON_RC=")))

    def row(pattern, label):
        line = next(lines, "")
        result = re.fullmatch(pattern, line)
        require(result, f"{label} failed or missing, got {line!r}")
        return result.groups()

    summary = {}
    for tag, depth in FORMATS.items():
        src, bpc, bpp = row(f"format={tag} source=" + BITMAP, tag)
        require((int(bpc), int(bpp)) == depth, f"unexpected source depth for {tag}")
        outputs = set()
        fractional = None
        for points in (56, 58, 59, 60, 64):
            for scale in (2, 3):
                lo, odd = divmod(points * scale, 2)
                hi = lo + odd
                case = f"format={tag} halfpoints={points} scale={scale}"
                row(f"{case} direct={lo}:1,{hi}:1", case + " direct")
                w, h, flags, bits, pixel = row(
                    r"wrapper=1 canvas=1 output=(\d+)x(\d+) info=" + BITMAP, case + " wrapper")
                require(w == h and lo <= int(w) <= hi, f"{case} invalid output {w}x{h}")
                require(0 < int(bits) <= int(pixel), f"{case} invalid depth")
                if odd:
                    fractional = int(w)
                outputs.add((flags, int(bits), int(pixel)))
        summary[tag] = (src, fractional, sorted(outputs))
    row("cases=70 passed=70", "matrix")
    row("ICON_RC=0", "process")
    require(next(lines, None) is None, "unexpected extra icon records")
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    try:
        results = verify(read_client_log(args.log))
    except (ValueError, OSError) as error:
        parser.error(str(error))
    for tag, (flags, size, outputs) in results.items():
        print(f"{tag} source={flags} fractional_px={size} outputs={outputs}")
    print("PASS 70 synthetic icon cases")
