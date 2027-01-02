#!/usr/bin/env python3
"""Strict offline K70U iPhone fileset prelink with the selected 24B156 inputs."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import tomllib

from fileset_inputs import CPU_PAGE_SIZE, check

ROOT = Path(__file__).resolve().parents[2]
KIT = "0ac4483f0ae82dda136c6fb831e43ddeb7924c30"


def require(value, message):
    if not value:
        raise ValueError(message)


def git(tree, *args):
    return subprocess.check_output(["git", "-C", tree, *args])


def native_page_site(path):
    # Diting redirects the 24B156 stack check to a 4 KiB-only compatibility
    # variable. Native 16 KiB XNU publishes PAGE_SHIFT_CONST in arm_init.
    record = json.loads(path.read_text("utf8"))
    sites = record["sites"]
    require(CPU_PAGE_SIZE == 16384 and len(sites) == 1
            and sites[0]["site"] == "0xfffffe0008143ee0"
            and sites[0]["native_symbol"] == "_unixnu_kernel_stack_shift"
            and sites[0].get("addend", 0) == 0, "unrecognized 24B156 page shift site")
    sites[0].update(native_symbol="_PAGE_SHIFT_CONST",
                    evidence="24B156 original PAGE_SHIFT_CONST slot. Native 16 KiB arm_init "
                             "sets the shift to 14 before the first component reads it.")
    path.write_text(json.dumps(record, indent=2) + "\n", "utf8")


def matcher(kit, diting, revision, tmp):
    # Isolate the reference matcher from the upstream checkout. Preserve
    # upstream's explicit page size and split __TEXT header accounting.
    for raw in git(kit, "ls-tree", "-r", "--name-only", "-z", KIT).split(b"\0"):
        if not raw.endswith((b".py", b".json")):
            continue
        name = raw.decode()
        path = tmp / name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_bytes(git(kit, "show", f"{KIT}:{name}"))
    diff = git(diting, "show", f"{revision}:patches/components-ios27/xnuprelink-conservative-reference.patch")
    for before, after in (
        (b"     args = parser.parse_args()\n@@ -343",
         b"     parser.add_argument('--page-size', type=lambda value: int(value, 0), choices=(4096, 16384), default=None,\n@@ -343"),
        (b"     image, report = emit(native_data, original_data, args.root, args.slide, initializers)\n",
         b"     image, report = emit(native_data, original_data, args.root, args.slide, initializers,\n"
         b"                          page_size=args.page_size or 4096)\n"),
        (b"         self.data[self.fileoff+32:self.fileoff+32+oldsize] = commands + bytes(oldsize-len(commands))\n",
         b"         write_len = max(oldsize, len(commands))\n"
         b"         self.data[self.fileoff+32:self.fileoff+32+write_len] = commands + bytes(write_len-len(commands))\n"),
    ):
        require(diff.count(before) == 1, f"unexpected matcher context {before!r}")
        diff = diff.replace(before, after)
    subprocess.run(["git", "apply", "--recount", "--exclude=README.md", "-"],
                   input=diff, cwd=tmp, check=True)
    native_page_site(tmp / "fixtures/fileset-24B156-symbols.json")
    tool = tmp / "emit_prelink.py"
    hook = "        # An experimental image binds every unmatched function start"
    source = tool.read_text("utf8")
    require(source.count(hook) == 1, "unknown emitter layout")
    # Run only after the kit has checked its own input and map identities.
    (tmp / "iterator_24b156.py").write_bytes(Path(__file__).with_name("iterator_24b156.py").read_bytes())
    tool.write_text(source.replace(hook, """        from iterator_24b156 import bind
        bind(pairing, original_data, native_data, reference_data)
        map_path = args.output.with_suffix('.map.json')
        atomic_write(map_path, json.dumps(pairing, indent=2).encode())
""" + hook), "utf8")
    return tool


def header(path, kind):
    with path.open("rb") as stream:
        magic, cpu, sub, filetype = struct.unpack("<4I", stream.read(16))
    require((magic, cpu, sub & 255, filetype) == (0xfeedfacf, 0x100000c, 2, kind),
            f"unexpected arm64e Mach-O type in {path.name}")


def verify(report, output):
    require(report.get("format") == "MH_FILESET" and report.get("mapping_complete") is True
            and report.get("candidate_written") is True and report.get("allow_missing") is False
            and report.get("page_size") == CPU_PAGE_SIZE, "incomplete or incompatible prelink")
    for key in ("missing", "stubbed"):
        require(isinstance(report.get(key), dict) and not any(report[key].values()), key)
    header(output, 12)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pairing", type=Path, help="reuse a verified kit map for the exact same inputs")
    for field in ("core", "diting", "manifest", "kernelcache", "native", "reference", "out"):
        parser.add_argument(field, type=Path)
    args = parser.parse_args()
    out = args.out.resolve()
    require(not out.is_relative_to(ROOT) and not out.exists(), "use a new external output directory")
    pins = tomllib.loads((ROOT / "iphone-reference.toml").read_text("utf8"))["iphone_reference"]
    profile = git(args.diting, "show", pins["revision"] + ":" + pins["path"])
    spec = tomllib.loads(profile.decode())["kernel"]["prelink"]
    header(args.native, 2)
    header(args.reference, 2)
    header(args.kernelcache, 12)
    require(args.reference.resolve() != args.native.resolve(), "separate RELEASE reference required")
    require(b"RELEASE_ARM64_BCM2837" in args.reference.read_bytes(), "expected a RELEASE build")
    require(spec["extra_args"] == ["--fileset-reference",
            "build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf",
            "--fileset-no-reference-order"], "unexpected reference policy")
    with tempfile.TemporaryDirectory() as d:
        tmp = Path(d)
        path = tmp / "profile.toml"
        path.write_bytes(profile)
        check(args.core, path, args.manifest, args.kernelcache, args.native)
        tool = matcher(args.core / "kits/XnuPrelink", args.diting, pins["revision"], tmp)
        out.mkdir(parents=True)
        output = out / "kernel.macho"
        cmd = [sys.executable, "-u", tool, "--kernel", args.native, "--prelinked", args.kernelcache,
               "--slide", spec["slide"], "--page-size", str(CPU_PAGE_SIZE), "--fileset-reference", args.reference,
               "--fileset-no-reference-order", "--early-security-init", spec["early_security_init"]]
        if args.pairing:
            cmd += ["--fileset-map", args.pairing]
        for root in spec["roots"]:
            cmd.extend(["--root", root])
        result = subprocess.run(cmd + ["--output", output])
        report = output.with_suffix(".json")
        if result.returncode:
            raise SystemExit(f"strict prelink failed in {out}, inspect any diagnostic report")
        verify(json.loads(report.read_text("utf8")), output)
        print("Strict fileset produced. Runtime qualification and root volume still pending.")


if __name__ == "__main__":
    main()
