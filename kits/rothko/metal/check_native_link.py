# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Audit the native portion of NativeMaliMetalV2 separately from Objective-C++ discovery."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import subprocess
import tempfile

from build_metal_bundle import ARCHIVES, MESA_REV, compile_args, require, stage
from probe_classic import FRAMEWORKS, LIBS, import_root


def arm64e(data, kind):
    require(len(data) >= 32 and struct.unpack_from("<4I", data) ==
            (0xfeedfacf, 0x100000c, 0x80000002, kind), "unexpected Mach-O target or type")


def members(data):
    """Darwin libtool archives have a BSD name prefix and optional symbol table."""
    require(data[:8] == b"!<arch>\n", "expected a regular archive")
    offset, count = 8, 0
    while offset < len(data):
        header = data[offset:offset+60]
        require(header[58:] == b"\x60\n" and header[48:58].strip().isdigit(), "bad member header")
        size = int(header[48:58])
        offset += 60
        end = offset + size
        require(0 < size and end <= len(data), "short member")
        name = header[:16].rstrip()
        start = offset
        if name.startswith(b"#1/"):
            require(name[3:].isdigit() and 0 < int(name[3:]) < size, "bad BSD name")
            start += int(name[3:])
            name = data[offset:start].rstrip(b"\0")
        if name not in (b"__.SYMDEF", b"__.SYMDEF SORTED", b"__.SYMDEF_64", b"__.SYMDEF_64 SORTED"):
            arm64e(data[start:end], 1)
            count += 1
        offset = end + (size & 1)
    require(offset == len(data) and count, "empty archive or incomplete padding")
    return count


def archives(folder):
    libs = [folder / "src" / path for path in ARCHIVES]
    total = sum(members(lib.read_bytes()) for lib in libs)
    print(f"Checked {total} arm64e MH_OBJECT inputs in {len(libs)} archives")
    return libs


def link(args, root, libs):
    require(subprocess.check_output(["git", "-C", args.mesa, "rev-parse", "HEAD"],
                                    text=True).strip() == MESA_REV, "wrong Mesa revision")
    files = [src for src in stage(args.nm.resolve(), root) if src.suffix != ".mm"]
    require(len(files) == 30, "native source selection")

    def compile_one(src):
        flags = compile_args(root, args.mesa, args.generated, args.shims, Path("/"), src)
        cpp = src.suffix == ".cpp"
        cmd = [args.cxx if cpp else args.cc, "-nostdlibinc"]
        if cpp:
            cmd += ["-nostdinc++", "-isystem", args.libcxx, "-D_LIBCPP_ABI_NAMESPACE=__1",
                    "-D_LIBCPP_ABI_VERSION=1", "-D_LIBCPP_PSTL_CPU_BACKEND_SERIAL=1",
                    "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE"]
        # libc++'s wrappers must appear before the corresponding Darwin C headers.
        subprocess.run([*cmd, "-isystem", args.darwin, *flags], check=True)
        arm64e(flags[-1].read_bytes(), 1)
        return flags[-1]

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        objects = list(pool.map(compile_one, files))
    target = [args.ld, "-arch", "arm64e", "-platform_version", "ios", "27.2", "27.2"]
    imports = root / "import-root"
    imports.mkdir()
    import_root(args.stubs, args.cc, target, imports)
    binary = root / "native-check.bundle"
    command = [*target, "-syslibroot", imports, "-L"+str(imports/"usr/lib"),
               "-F"+str(imports/"System/Library/Frameworks"), "-bundle", "-undefined", "error",
               "-o", binary, *objects, *libs, *["-l"+n for n in LIBS]]
    for name in FRAMEWORKS:
        command.extend(["-framework", name])
    subprocess.run(command, check=True)
    arm64e(binary.read_bytes(), 8)
    print(f"Strict native link, {len(objects)} objects, {binary.stat().st_size} bytes. "
          "Temporary link probe only. No Objective-C++ plugin or device execution.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mesa-ios", type=Path, required=True)
    parser.add_argument("--archives-only", action="store_true")
    paths = ("nm", "mesa", "generated", "shims", "libcxx", "darwin", "stubs")
    for key in paths:
        parser.add_argument("--"+key, type=Path)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ld", default="ld")
    parser.add_argument("--jobs", type=int, default=4)
    options = parser.parse_args()
    libraries = archives(options.mesa_ios)
    if not options.archives_only:
        if any(getattr(options, key) is None for key in paths) or not 1 <= options.jobs <= 64:
            parser.error("linking requires all input directories and 1..64 compiler workers")
        with tempfile.TemporaryDirectory() as tmp:
            link(options, Path(tmp).resolve(), libraries)
