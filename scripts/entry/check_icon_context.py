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


def verify(text, *, reproduce_gray8=False):
    """Default to a clean matrix. Explicit replay matches only the F46dv failure."""
    records = [s.strip() for s in text.splitlines() if s.strip().startswith(
        ("format=", "wrapper=", "cases=", "ICON_RC=", "descriptor=", "gray_to_bgra "))]
    control = any(s.startswith(("descriptor=", "gray_to_bgra ")) for s in records)
    require(not (control and reproduce_gray8), "F46dv did not include the conversion control")
    lines = iter(records)

    def row(pattern, label):
        line = next(lines, "")
        result = re.fullmatch(pattern, line)
        require(result, f"{label} failed or missing, got {line!r}")
        return result.groups()

    summary = {}
    for tag, depth in FORMATS.items():
        src, bpc, bpp = row(f"format={tag} source=" + BITMAP, tag)
        require((int(bpc), int(bpp)) == depth, f"unexpected source depth for {tag}")
        if reproduce_gray8:
            expected_src = ("2002" if tag.endswith("-bgra8") else
                            "1101" if tag.endswith("-rgba16f") else "0")
            require(src == expected_src, f"unexpected F46dv source flags for {tag}")
        if control:
            row(f"descriptor={tag} " + r"has_space=[01] model=-?\d+ mask=[01] alpha=\d+",
                tag + " descriptor")
        outputs = set()
        fractional = None
        for points in (56, 58, 59, 60, 64):
            for scale in (2, 3):
                lo, odd = divmod(points * scale, 2)
                hi = lo + odd
                case = f"format={tag} halfpoints={points} scale={scale}"
                row(f"{case} direct={lo}:1,{hi}:1", case + " direct")
                if reproduce_gray8 and tag == "gray8":
                    row("wrapper=0 canvas=0 output=0x0 info=0 bpc=0 bpp=0", case + " nil wrapper")
                    continue
                w, h, flags, bits, pixel = row(
                    r"wrapper=1 canvas=1 output=(\d+)x(\d+) info=" + BITMAP, case + " wrapper")
                require(w == h and lo <= int(w) <= hi, f"{case} invalid output {w}x{h}")
                require(0 < int(bits) <= int(pixel), f"{case} invalid depth")
                if reproduce_gray8:
                    expected = ("1101", "16", "64") if tag.startswith("p3-") else ("1", "8", "32")
                    require(int(w) == hi and (flags, bits, pixel) == expected,
                            f"{case} unexpected F46dv output")
                if odd:
                    fractional = int(w)
                outputs.add((flags, int(bits), int(pixel)))
        if control and tag == "gray8":
            row("gray_to_bgra colors=1 wrapper=1 canvas=1 output=(?:88x88|89x89)",
                "gray conversion control")
        summary[tag] = (src, fractional, sorted(outputs))
    row("cases=70 passed=60" if reproduce_gray8 else "cases=70 passed=70", "matrix")
    row("ICON_RC=4" if reproduce_gray8 else "ICON_RC=0", "process")
    require(next(lines, None) is None, "unexpected extra icon records")
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--reproduce-gray8", action="store_true",
                        help="require the exact F46dv 60/70 failure with exit 4")
    args = parser.parse_args()
    try:
        results = verify(read_client_log(args.log), reproduce_gray8=args.reproduce_gray8)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    for tag, (flags, size, outputs) in results.items():
        print(f"{tag} source={flags} fractional_px={size} outputs={outputs}")
    if args.reproduce_gray8:
        print("REPRODUCED 60/70, all ten gray8 wrappers nil, ICON_RC=4")
    else:
        print("PASS 70 synthetic icon cases")
