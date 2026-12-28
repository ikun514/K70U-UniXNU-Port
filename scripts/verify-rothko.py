#!/usr/bin/env python3
"""Offline check of the K70U source pins and optional XNU patch replay."""

import argparse
from pathlib import Path
import subprocess
import sys

from rothko_project.config import check_inputs, check_profile
from rothko_project.legacy import legacy_series, replay

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xnu", type=Path, help="Optional historical replay only (not iOS 27)")
    parser.add_argument("--profile", type=Path, help="Compare an external iPhone profile.toml")
    args = parser.parse_args()
    try:
        check_inputs()
        if args.profile:
            check_profile(args.profile)
        if args.xnu:
            replay(args.xnu.resolve(), *legacy_series())
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
