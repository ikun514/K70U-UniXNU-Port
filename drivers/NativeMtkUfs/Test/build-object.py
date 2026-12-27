#!/usr/bin/env python3
"""Build the disabled rothko UFS driver against the prepared UniXNU iPhone tree."""
import argparse
import json
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile


def build(tree, storage, out):
    obj = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT"
    record = json.loads((obj / "IOPlatformExpert.cpo.json").read_text().strip().rstrip(","))
    source = Path(__file__).resolve().parents[1] / "NativeMtkUfs.cpp"
    compile_command = runpy.run_path(str(tree / "scripts/build-sheng-source-drivers.py"))["compile_command"]
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as work:
        root = Path(work)
        (root / "IOKit").mkdir()
        (root / "IOKit/storage").symlink_to(storage, target_is_directory=True)
        (root / "TargetConditionals.h").symlink_to(tree / "scripts/linux/TargetConditionals.h")
        output = root / "NativeMtkUfs.o"
        cmd = compile_command(record, source, output, ["-I", str(root)], [
            "-fno-lto", "-Wno-error=missing-designated-field-initializers",
        ])
        subprocess.run(cmd, cwd=record["directory"], check=True)
        with output.open("rb") as f:
            magic, cpu, subtype, kind = struct.unpack("<4I", f.read(16))
        if (magic, cpu, subtype & 0xffffff, kind) != (0xfeedfacf, 0x100000c, 2, 1):
            raise SystemExit("Expected an arm64e Mach-O object")
        dest = output.replace(out / output.name)
        print(f"{dest} arm64e MH_OBJECT {dest.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="Prepared iPhone kernel tree with compile records")
    parser.add_argument("storage", type=Path, help="Public Apple IOStorageFamily source directory")
    parser.add_argument("out", type=Path, help="External output directory")
    args = parser.parse_args()
    build(args.tree.resolve(), args.storage.resolve(), args.out.resolve())
