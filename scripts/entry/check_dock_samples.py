# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Count exact Home pixel matches while opening Control Center on the N12.

Use the settled Home preview from the *same* boot. This is a spatial
comparison, not evidence that any given buffer or command caused a match.
"""
import argparse
from pathlib import Path

from check_preview_scissors import preview
from usb_debug import HEIGHT, WIDTH


def reference(home):
    """Keep high-chroma samples in the Dock band, excluding the gray backing."""
    if (WIDTH, HEIGHT) != (610, 1356):
        raise ValueError("expected N12 half-resolution previews")
    rows = preview(home)
    points = []
    for y in range(1160, HEIGHT):
        for i in range(0, WIDTH * 3, 3):
            rgb = rows[y][i:i+3]
            if max(rgb) - min(rgb) >= 40:
                points.append((y, i, rgb))
    if not points:
        raise ValueError("no chromatic Dock samples in Home reference")
    return points


def matches(points, capture):
    rows = preview(capture)
    return sum(rows[y][i:i+3] == rgb for y, i, rgb in points)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("home", type=Path)
    cli.add_argument("captures", type=Path, nargs="+")
    args = cli.parse_args()
    try:
        points = reference(args.home.read_bytes())
        for n, capture in enumerate(args.captures, 1):
            count = matches(points, capture.read_bytes())
            print(f"sample={n} unchanged={count} reference={len(points)}")
    except (ValueError, OSError) as exc:
        cli.error(str(exc))
