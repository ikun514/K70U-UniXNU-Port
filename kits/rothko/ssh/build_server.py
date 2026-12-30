# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-build the USB lab server outside the port. Does not install or enroll it."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tarfile

HERE = Path(__file__).resolve().parent
RELEASE = "dropbear-2026.95"
SHA256 = "931b8ed5e8f5493951af656bf0e52164e7cc49a073f8942fabb580472680ad36"


def sources(root, base, group, library=False):
    make = (root / base / "Makefile.in").read_text().replace("\\\n", " ")
    objects = re.search("^" + group + "=(.*)$", make, re.M)[1].split()
    for obj in objects:
        if not obj.endswith(".o"):
            continue
        src = (base if library else Path("src")) / Path(obj).with_suffix(".c")
        flags = ["-DLTC_SOURCE"] if base.name == "libtomcrypt" else []
        if src.name == "aes_enc.c":
            src = src.with_name("aes.c")
            flags.append("-DENCRYPT_ONLY")
        if src.name == "sshpty.c":
            flags.extend(["-include", "darwinpty.h"])
        yield src, Path("obj") / base / obj, flags


def inspect(binary):
    data = binary.read_bytes()
    magic, arch, subtype, kind, count, size, flags, _ = struct.unpack_from("<8I", data)
    if (magic, arch, subtype, kind) != (0xfeedfacf, 0x100000c, 0, 2) or not flags & 0x200000:
        raise ValueError("expected arm64 PIE executable")
    offset = 32
    libs, platforms, signatures = [], [], []
    for _ in range(count):
        cmd, n = struct.unpack_from("<II", data, offset)
        if n < 8 or n % 8 or offset + n > 32 + size:
            raise ValueError("invalid load command size")
        if cmd == 0x32:
            platforms.append(struct.unpack_from("<II", data, offset + 8))
        elif cmd in (0xc, 0x80000018, 0x8000001f, 0x80000023, 0x20):
            start, = struct.unpack_from("<I", data, offset + 8)
            libs.append(data[offset + start:offset + n].split(b"\0")[0])
        elif cmd == 0x1d:
            pos, length = struct.unpack_from("<II", data, offset + 8)
            if pos + length > len(data) or data[pos:pos+4] != bytes.fromhex("fade0cc0"):
                raise ValueError("invalid signature container")
            signatures.append(length)
        offset += n
    if offset != 32 + size or platforms != [(2, 17 << 16)] or len(signatures) != 1:
        raise ValueError("expected iOS 17 deployment target and one signature")
    if libs != [b"/usr/lib/libSystem.B.dylib"]:
        raise ValueError("unexpected dylib dependencies")
    print(f"arm64 iOS PIE, libSystem, {len(data)} bytes, signature container {signatures[0]} bytes")


def build(args):
    dest = args.output.resolve()
    if dest.is_relative_to(HERE.parents[2]):
        raise ValueError("use a private output directory outside the checkout")
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != SHA256:
        raise ValueError("unexpected Dropbear release")
    config = args.config.read_text()
    for feature in ("HAVE_OPENPTY", "HAVE_FORK", "HAVE_GETUSERSHELL"):
        if not re.search(r"^#define " + feature + r"\b", config, re.M):
            raise ValueError("missing Darwin configure feature " + feature)
    dest.mkdir(parents=True, exist_ok=False)
    with tarfile.open(args.archive, "r:bz2") as archive:
        archive.extractall(dest, filter="data")
    root = dest / RELEASE
    shutil.copyfile(args.config, root / "config.h")
    shutil.copyfile(HERE / "localoptions.h", root / "localoptions.h")
    # Zig 0.13 Darwin headers omit util.h. Only sshpty.c needs this declaration.
    (root / "darwinpty.h").write_text(
        "struct termios;\nstruct winsize;\n"
        "int openpty(int *, int *, char *, struct termios *, struct winsize *);\n")
    defaults = (root / "src/default_options.h").read_text()
    guarded = re.sub(r"^( *#define ([^ \n]+) .*)$", r"#ifndef \2\n\1\n#endif", defaults, flags=re.M)
    (root / "default_options_guard.h").write_text(guarded)
    server, libs = [], []
    for group in ("_COMMONOBJS", "_CLISVROBJS", "_SVROBJS"):
        server.extend(sources(root, Path("."), group))
    for lib in ("libtommath", "libtomcrypt"):
        libs.extend(sources(root, Path(lib), "OBJECTS", True))

    def run(*cmd):
        subprocess.run(cmd, cwd=root, check=True)

    zig, sdk = args.zig.resolve(), args.sdk.resolve()
    headers = zig.parent / "lib/libc/include/any-macos-any"

    def compile_one(job):
        src, obj, flags = job
        (root / obj.parent).mkdir(parents=True, exist_ok=True)
        run(zig, "cc", "-target", "aarch64-ios", "-isystem", headers, "-isysroot", sdk,
            "-Os", "-fno-strict-overflow", "-DLOCALOPTIONS_H_EXISTS", "-DDROPBEAR_SERVER",
            "-I.", "-Isrc", "-Ilibtomcrypt/src/headers", "-Ilibtommath",
            "-Wno-deprecated-declarations", *flags, "-c", src, "-o", obj)

    print(f"Compiling {len(server)} server and {len(libs)} bundled library objects", flush=True)
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        list(pool.map(compile_one, server + libs))
    (root / "obj/lib.rsp").write_text("".join(obj.as_posix() + "\n" for _, obj, _ in libs))
    run(zig, "ar", "rcs", "obj/libtom.a", "@obj/lib.rsp")
    run(args.lld.resolve(), "-flavor", "darwin", "-arch", "arm64", "-platform_version",
        "ios", "17.0", "17.0", "-syslibroot", sdk, "-L" + str(sdk / "usr/lib"),
        "-dead_strip", "-pie", "-adhoc_codesign", "-lSystem", *(obj for _, obj, _ in server),
        "obj/libtom.a", "-o", "obj/dropbear")
    inspect(root / "obj/dropbear")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("archive", "config", "zig", "lld", "sdk", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("-j", "--jobs", type=int, default=4)
    build(parser.parse_args())
