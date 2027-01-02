# SPDX-License-Identifier: MIT
"""Exercise the display server live configuration on a Linux host."""
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        name = "RothkoLiveDebug.hpp"
        src = (HERE / name).read_text(encoding="utf8")
        prefix = "/private/var/mobile/Library/Caches/com.apple.backboardd/"
        assert src.count(prefix) == 3
        (root / name).write_text(src.replace(prefix, ""), encoding="utf8")
        test = "test_live_debug.cpp"
        (root / test).write_bytes((HERE / test).read_bytes())
        subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", "-pthread",
                        "-I"+str(HERE.parents[2] / "drivers/RothkoMaliCsf"), test,
                        "-o", "live"], cwd=root, check=True)
        subprocess.run(["./live"], cwd=root, check=True)
        print("live configuration and bounded conversion checks passed")


if __name__ == "__main__":
    main()
