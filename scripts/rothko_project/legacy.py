"""Historical patch inventory and optional replay. Not the current iOS build."""

import os
from pathlib import Path
import re
import subprocess
import tempfile

from .config import ROOT, load, require

def legacy_series():
    xnu = load("iphone-reference.toml")["legacy_xnu"]
    for revision in (xnu["base"], xnu["final"]):
        require(re.fullmatch("[0-9a-f]{40}", revision), "Expected a full commit ID")
    require(xnu["series"] == "patches/xnu/series-legacy", "Unexpected series path")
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
    print(f"Legacy replay only: {len(patches)} patches | "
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


