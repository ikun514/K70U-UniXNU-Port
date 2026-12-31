# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build standalone iOS diagnostics outside the device tree."""
import argparse
from pathlib import Path
import runpy
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def build(zig, lld, sdk, output, program="icon"):
    source = {"icon": "icon_context.c", "over": "over_client.c", "mali": "mali_csf_smoke.c"}[program]
    if output.exists() or output.resolve().is_relative_to(HERE.parents[2]):
        raise ValueError("choose a new output file outside the device tree")
    with tempfile.TemporaryDirectory() as folder:
        obj = Path(folder)/"diagnostic.o"
        binary = Path(folder)/("rothko-"+program)
        subprocess.run([zig, "cc", "-target", "aarch64-ios", "-isystem",
                        zig.parent/"lib/libc/include/any-macos-any", "-isysroot", sdk,
                        "-Os", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-c", HERE/source, "-o", obj], check=True)
        subprocess.run([lld, "-flavor", "darwin", "-arch", "arm64", "-platform_version",
                        "ios", "17.0", "17.0", "-syslibroot", sdk, "-L"+str(sdk/"usr/lib"),
                        "-dead_strip", "-pie", "-adhoc_codesign", "-lSystem", obj,
                        "-o", binary], check=True)
        runpy.run_path(str(HERE.parent/"ssh/build_server.py"))["inspect"](binary)
        data = binary.read_bytes()
        runpy.run_path(str(HERE.parent/"ssh/package.py"))["verify"](data)
        with output.open("xb") as f:
            f.write(data)
        output.chmod(0o755)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("zig", "lld", "sdk", "output"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--program", choices=("icon", "over", "mali"), default="icon")
    build(**vars(parser.parse_args()))
