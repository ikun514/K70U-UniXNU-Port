# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the mobile account's POSIX shell with mksh's Darwin configure results."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import subprocess
import tarfile

from build_server import HERE, inspect

SHA256 = "77ae1665a337f1c48c61d6b961db3e52119b38e58884d1c89684af31f87bc506"


def build(args):
    dest = args.output.resolve()
    if dest.is_relative_to(HERE.parents[2]):
        raise ValueError("use a private output directory outside the checkout")
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != SHA256:
        raise ValueError("expected mksh R59c")
    settings = dict(row.split("=", 1) for row in args.config.read_text().splitlines()
                    if row.startswith(("CPPFLAGS=", "SRCS=")))
    flags = settings["CPPFLAGS"].split()
    if "-D_DARWIN_C_SOURCE" not in flags or "-DMKSH_SMALL" not in flags:
        raise ValueError("expected mksh small Darwin configuration")
    sources = [Path(p) for p in settings["SRCS"].split()]
    if not sources or any(src.name != str(src) or src.suffix != ".c" for src in sources):
        raise ValueError("unexpected mksh source list")
    dest.mkdir(parents=True, exist_ok=False)
    with tarfile.open(args.archive, 'r:gz') as archive:
        archive.extractall(dest, filter="data")
    root = dest / "mksh"

    def run(*cmd):
        subprocess.run(cmd, cwd=root, check=True)

    for gen in ("rlimits", "sh_flags", "ulimits"):
        run(args.sh.resolve(), "-c", f"export PATH=/usr/bin:$PATH\n"
            f"srcfile=./{gen}.opt\nBUILDSH_RUN_GENOPT=1\n. ./Build.sh")
    zig, sdk = args.zig.resolve(), args.sdk.resolve()
    headers = zig.parent / "lib/libc/include/any-macos-any"

    def compile_one(src):
        run(zig, "cc", "-target", "aarch64-ios", "-isystem", headers, "-isysroot", sdk,
            "-Os", "-fwrapv", *flags, "-c", src, "-o", src.with_suffix(".o"))

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        list(pool.map(compile_one, sources))
    run(args.lld.resolve(), "-flavor", "darwin", "-arch", "arm64", "-platform_version",
        "ios", "17.0", "17.0", "-syslibroot", sdk, "-L" + str(sdk / "usr/lib"),
        "-dead_strip", "-pie", "-adhoc_codesign", "-lSystem",
        *(src.with_suffix(".o") for src in sources), "-o", "sh")
    inspect(root / "sh")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("archive", "config", "zig", "lld", "sdk", "output", "sh"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("-j", "--jobs", type=int, default=4)
    build(parser.parse_args())
