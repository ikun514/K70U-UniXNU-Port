#!/usr/bin/env python3
"""Build the disabled rothko UFS driver against the prepared UniXNU iPhone tree."""
import argparse
import json
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile


def verify_object(output):
    with output.open("rb") as f:
        magic, cpu, subtype, kind = struct.unpack("<4I", f.read(16))
    if (magic, cpu, subtype & 0xffffff, kind) != (0xfeedfacf, 0x100000c, 2, 1):
        raise SystemExit(f"Expected an arm64e Mach-O object: {output}")


def build(tree, storage, out, linker=None):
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
        def compile_object(path, *extra):
            output = root / (path.stem + ".o")
            cmd = compile_command(record, path, output, ["-I", str(root)], [
                "-fno-lto", "-Wno-error=missing-designated-field-initializers", *extra,
            ])
            subprocess.run(cmd, cwd=record["directory"], check=True)
            verify_object(output)
            return output

        driver = compile_object(source)
        outputs = [driver]
        if linker:
            # This object contains a second IOBlockStorageDevice. Never load it
            # alongside the iPhone IOStorageFamily or put it in a boot fileset.
            base = compile_object(storage / "IOBlockStorageDevice.cpp",
                                  "-Wno-error=deprecated-declarations")
            combined = root / "UfsHostLinkTest.o"
            subprocess.run([linker, "-r", "-arch", "arm64e", "-o", combined, driver, base],
                           check=True)
            verify_object(combined)
            for obj in (driver, combined):
                names = subprocess.check_output(["llvm-nm", "-j", "-u", obj], text=True).splitlines()
                deps = [name for name in names if "20IOBlockStorageDevice" in name]
                if (obj == driver) != bool(deps):
                    raise SystemExit(f"Unexpected base class imports in {obj.name}: {deps}")
                print(f"{obj.name}: {len(names)} imports, {len(deps)} from IOBlockStorageDevice")
            outputs.append(combined)
        for output in outputs:
            dest = output.replace(out / output.name)
            print(f"{dest} arm64e MH_OBJECT {dest.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="Prepared iPhone kernel tree with compile records")
    parser.add_argument("storage", type=Path, help="Public Apple IOStorageFamily source directory")
    parser.add_argument("out", type=Path, help="External output directory")
    parser.add_argument("--test-ld64", type=Path,
                        help="Apple ld64 for a host-only partial link against the public base class")
    args = parser.parse_args()
    build(args.tree.resolve(), args.storage.resolve(), args.out.resolve(), args.test_ld64)
