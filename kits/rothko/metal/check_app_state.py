# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify a fixed LSApplicationProxy inventory without printing device strings."""
import argparse
from pathlib import Path
import re
import runpy

ROOT = Path(__file__).resolve().parents[3]
NAMES = sorted(runpy.run_path(str(ROOT / "scripts/entry/check_varstore.py"))["FULL_SYSTEM_APPS"])
FLAGS = ("installed", "placeholder", "prohibited", "restricted", "removed", "hidden")
ROW = re.compile(r"LS index=(\d+) proxy=([01]) id=([01]) os=([01])" +
                 "".join(" "+key+"=(-1|0|1)" for key in FLAGS))


def parse(text):
    lines = iter(text.splitlines())
    caps, rows, confirmed = {}, {}, 0
    for key in ("still-camera", "watch-companion"):
        match = re.fullmatch(r"CAP "+key+" value=(-1|0|1)", next(lines, ""))
        if not match:
            raise ValueError("missing or invalid capability")
        caps[key] = int(match[1])
    for index, name in enumerate(NAMES):
        row = ROW.fullmatch(next(lines, ""))
        if not row or int(row[1]) != index:
            raise ValueError("missing or out-of-order LS record")
        values = dict(zip(("proxy", "id", "os", *FLAGS), map(int, row.groups()[1:])))
        if not values["proxy"] and (values["id"] or values["os"] or any(values[k] != -1 for k in FLAGS)):
            raise ValueError("properties reported without a proxy")
        ok = (all(values[k] for k in ("proxy", "id", "os")) and
              values["installed"] == 1 and values["placeholder"] == 0)
        confirmed += ok
        rows[name] = dict(values, confirmed=ok)
    rc = 0 if confirmed == 52 else 84
    if len(rows) != 52 or list(lines) != [f"LS checked=52 confirmed={confirmed}", f"LS_RC={rc}"]:
        raise ValueError("invalid LS summary or process exit")
    return caps, rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    capabilities, apps = parse(args.log.read_text(encoding="utf-8-sig"))
    print("Capabilities", capabilities)
    print("Confirmed", sum(row["confirmed"] for row in apps.values()), "of 52")
    for name, row in apps.items():
        if not row["confirmed"] or any(row[k] == 1 for k in FLAGS[2:]):
            print(name, row)
    raise SystemExit(0 if all(row["confirmed"] for row in apps.values()) else 1)
