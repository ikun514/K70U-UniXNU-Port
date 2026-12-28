#!/usr/bin/env python3
"""Show a compact, read-only project handoff from porting.toml."""
import argparse
import json
from pathlib import Path
import sys

from rothko_project.record import load_record, summarize

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--record", type=Path, default=ROOT / "porting.toml")
    parser.add_argument("--area", action="append", default=[], help="Filter by area ID; repeatable")
    parser.add_argument("--json", action="store_true", help="Output machine-readable JSON")
    args = parser.parse_args()
    try:
        data = summarize(load_record(args.record), args.area)
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        device = data["device"]
        print(f"{device['name']} | {device['soc']} | {device['os_profile']}")
        print(device["summary"])
        print("Recorded status, not a fresh hardware test.")
        for area in data["areas"]:
            counts = area["evidence_count"]
            print(f"\n[{area['id']}] {area['status']} "
                  f"(source={counts['source']}, host={counts['host']}, device={counts['device']})")
            for limit in area["limits"]:
                print(f"  Limit: {limit}")
            for action in area["next_action"]:
                print(f"  Next:  {action}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
