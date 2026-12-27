#!/usr/bin/env python3
"""Offline check of the K70U source pins and optional XNU patch replay."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def load(name):
    with (ROOT / name).open("rb") as file:
        return tomllib.load(file)


def check_inputs():
    board = load("board.toml")["board"]
    record = load("porting.toml")["device"]
    for key in ("name", "soc", "os_profile"):
        require(board[key] == record[key], f"Board / record mismatch: {key}")
    require((board["name"], board["soc"]) == ("rothko", "MT6989"), "Wrong target")
    lock = load("unixnu.lock")
    xnu = lock["xnu"]
    feeds = {item["name"]: item for item in load("feeds.toml")["source"]}
    soc = board["soc_source"]
    require(feeds[soc]["commit"] == lock["source"][soc]["commit"], "SoC pin mismatch")
    require(feeds["xnu"]["ref"] == xnu["branch"], "XNU branch mismatch")
    require(feeds["xnu"]["commit"] == xnu["final"], "XNU pin mismatch")
    for revision in (xnu["base"], xnu["final"], feeds[soc]["commit"]):
        require(re.fullmatch("[0-9a-f]{40}", revision), "Expected a full commit ID")
    require(xnu["series"] == "patches/xnu/series", "Unexpected series path")
    series = ROOT / xnu["series"]
    names = [s.strip() for s in series.read_text(encoding="utf-8").splitlines()
             if s.strip() and not s.lstrip().startswith("#")]
    files = sorted(p.name for p in series.parent.glob("*.patch"))
    require(names and names == files, "Missing, extra, repeated or out-of-order patches")
    patches = []
    for number, name in enumerate(names, 1):
        require(name.startswith(f"{number:04d}-"), f"Bad patch number: {name}")
        path = series.parent / name
        with path.open("rb") as file:
            header = re.match(rb"From ([0-9a-f]{40}) ", file.readline())
        require(header, f"Missing git format-patch header: {name}")
        patches.append((path, header[1].decode("ascii")))
    require(patches[-1][1] == xnu["final"], "Last patch differs from XNU pin")
    print(f"OK rothko MT6989 {board['os_profile']} | {len(patches)} patches | "
          f"{xnu['base'][:8]} -> {xnu['final'][:8]}", flush=True)
    return xnu, patches


def replay(repo, xnu, patches):
    # Never check out XNU or touch the supplied repository's index or branches.
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}

    def git(directory, *args):
        return subprocess.check_output(["git", "-C", str(directory), *args],
                                       env=env, text=True).strip()

    objects = git(repo, "rev-parse", "--path-format=absolute", "--git-path", "objects")
    with tempfile.TemporaryDirectory(prefix="rothko-check-") as tmp:
        git(tmp, "init", "--bare", "--quiet")
        (Path(tmp) / "objects/info/alternates").write_text(
            Path(objects).as_posix() + "\n", encoding="utf-8", newline="\n")
        git(tmp, "read-tree", xnu["base"])
        parent = xnu["base"]
        for path, commit in patches:
            require(git(tmp, "rev-parse", commit + "^") == parent,
                    f"History mismatch at {path.name}")
            git(tmp, "apply", "--cached", "--whitespace=nowarn", str(path))
            tree = git(tmp, "write-tree")
            require(tree == git(tmp, "rev-parse", commit + "^{tree}"),
                    f"Tree mismatch after {path.name}")
            parent = commit
        print(f"OK {len(patches)} intermediate trees matched. Final tree: {tree}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xnu", type=Path, help="Local xnu-mtk repository with rothko history")
    args = parser.parse_args()
    try:
        xnu, patches = check_inputs()
        if args.xnu:
            replay(args.xnu.resolve(), xnu, patches)
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
