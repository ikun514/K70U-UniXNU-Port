#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the arm64e 24B156 Metal bundle from pinned NativeMaliMetal and iOS Mesa."""
import argparse
from hashlib import sha256
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import plistlib
import runpy
import shutil
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
DEVICE = HERE.parents[2]
NAME = "NativeMaliMetalV2"
REV = "7445c697949f8f70f412f2cf872188f00cb7413c"
PATCH_COUNT = 23
MESA_REV = "44945d704522ab12da29e6ab039c437337e2ee10"
TARGET = "arm64e-apple-ios27.2"
PARTS = ("air-to-nir", "compiler", "csf-mali", "cache", "runtime")
OBJC = {"NMMDeviceQueue", "NMMPipelineLibrary", "NMMResourceEncoders", "NMMTelemetryPolicy"}
ARCHIVES = """
panfrost/lib/libpan-arch-v12.a
panfrost/lib/libpan-format-v12.a
panfrost/lib/libpanfrost_lib.a
panfrost/compiler/libpanfrost_compiler.a
panfrost/compiler/bifrost/libpanfrost_bifrost.a
panfrost/compiler/bifrost/libpanfrost_bifrost_disasm.a
panfrost/compiler/bifrost/valhall/libpanfrost_valhall_disasm.a
panfrost/compiler/midgard/libpanfrost_midgard.a
panfrost/compiler/midgard/libpanfrost_midgard_disasm.a
panfrost/model/libpanfrost_model_lib.a
compiler/nir/libnir.a
compiler/libcompiler.a
util/libmesa_util.a
util/libmesa_util_simd.a
util/blake3/libblake3.a
c11/impl/libmesa_util_c11.a
""".split()


def require(ok, why):
    if not ok:
        raise ValueError(why)


def stage(repo, root):
    # Use an isolated index and work tree. Never patch the caller's checkout.
    env = dict(os.environ, GIT_INDEX_FILE=str(root / "source.index"), GIT_WORK_TREE=str(root))
    def git(*args, data=None):
        subprocess.run(["git", "-C", repo, "-c", "core.autocrlf=false", *args],
                       check=True, input=data, env=env)
    git("read-tree", REV)
    patches = sorted((DEVICE / "patches/native-mali-v12").glob("*.patch"))
    require([int(p.name[:4]) for p in patches] == list(range(1, PATCH_COUNT + 1)), "unexpected v12 patch series")
    for patch in patches:
        git("apply", "--cached", "--whitespace=nowarn", "-", data=patch.read_bytes().replace(b"\r\n", b"\n"))
    git("checkout-index", "--all")
    plugin = root / "objc" / NAME
    info = plistlib.loads((plugin / "Info.plist").read_bytes())
    require(info["NSPrincipalClass"] == NAME+"Device" and info["CFBundleExecutable"] == NAME
            and info["CFBundleIdentifier"] == "org.unixnu."+NAME, "plugin identity mismatch")
    objc = sorted(plugin.glob("*.mm"))
    require({p.stem for p in objc} == OBJC, "unexpected Objective-C++ source set")
    require("open_rothko_metal_backend(port, err)" in (plugin/"NMMDeviceQueue.mm").read_text("utf8"),
            "missing G720 accelerator binding")
    files = []
    for part in PARTS:
        files.extend(sorted(p for p in (root / part / "src").iterdir()
                            if p.suffix in (".c", ".cpp") and p.name != "air_to_nir_cabi.cpp"))
    require(len(files) == 30 and len({p.stem for p in files}) == 30, "unexpected native source set")
    # Apply the upstream MTLB v2.2 VALUE_SYMTAB fix to this build only.
    reader = root / "air-to-nir/src/bitcode_reader.cpp"
    patch = runpy.run_path(str(root / "compiler/tools/stage_bitcode_reader.py"))
    files[files.index(reader)] = patch["stage_bitcode_reader"](reader, root / "gen")
    return files + objc


def compile_args(root, mesa, build, shims, sdk, src):
    flags = ["-target", TARGET, "-isysroot", sdk, "-fPIC", "-O2", "-DNDEBUG",
             "-D_DARWIN_C_SOURCE", "-DNM_AIR_HAS_MESA=1", "-DPAN_ARCH=12",
             "-DNM_TARGET_IOS_24B156=1", "-DROTHKO_SHARED_SYNC=1", "-DUTIL_ARCH_LITTLE_ENDIAN=1", "-DUTIL_ARCH_BIG_ENDIAN=0",
             "-DHAVE_PTHREAD=1", "-DHAVE_STRUCT_TIMESPEC=1", "-DHAVE_TIMESPEC_GET=1",
             "-DHAVE_FUNC_ATTRIBUTE_PACKED=1", "-DHAVE_FUNC_ATTRIBUTE_UNUSED=1"]
    flags.extend("-DHAVE___BUILTIN_"+n+"=1" for n in
                 "FFS FFSLL CTZ CTZLL CLZ CLZLL POPCOUNT POPCOUNTLL BSWAP32 BSWAP64".split())
    paths = [HERE, DEVICE / "drivers/RothkoMaliCsf", shims]
    paths.extend(root / part / "include" for part in PARTS)
    paths.extend(root / part / "src" for part in PARTS)
    for base in (build, mesa):
        paths.extend(base / sub for sub in (
            "include", "src", "src/compiler", "src/compiler/nir", "src/panfrost",
            "src/panfrost/lib", "src/panfrost/model", "src/panfrost/genxml",
            "src/panfrost/compiler", "src/panfrost/compiler/bifrost",
            "src/panfrost/compiler/bifrost/valhall"))
    paths.extend((build / "src/util", mesa / "src/util", mesa / "include/drm-uapi"))
    flags.extend("-I"+str(p) for p in paths)
    flags.append("-std=gnu11" if src.suffix == ".c" else "-std=c++20")
    if src.suffix == ".mm":
        flags.extend(["-fobjc-arc", "-fblocks"])
    return [*flags, "-c", src, "-o", root / (src.stem + ".o")]


def stage_rgha(root, path):
    if not path:
        return []
    data = path.read_bytes()
    require(sha256(data).hexdigest() == "452101de71e3ba911446af174e4a58a1abb5f3afa7f74513d142a3c95b366408",
            "unexpected G720 AIR, use test_rgha.py with LLVM 14")
    header = root / "RothkoRghaAir.inc"
    with header.open("x", encoding="ascii") as out:
        for i in range(0, len(data), 16):
            print(",".join(f"0x{b:02x}" for b in data[i:i+16]) + ",", file=out)
    return ["-DROTHKO_RGHA_LIVE=1", "-I"+str(root)]


def build_bundle(args, root, sources):
    require(not args.output.exists() and args.output.name == NAME+".bundle", "choose a new bundle directory")
    require(not args.output.resolve().is_relative_to(DEVICE), "output must be outside the device tree")
    sdk = args.sdk
    require((sdk / "System/Library/Frameworks/Metal.framework/Headers/Metal.h").is_file(),
            "iPhoneOS SDK framework headers required")
    require(subprocess.check_output(["git", "-C", args.mesa, "rev-parse", "HEAD"],
                                    text=True).strip() == MESA_REV, "wrong Mesa revision")
    libs = [args.mesa_ios / "src" / p for p in ARCHIVES]
    for path in libs + [args.shims/"xf86drm.h", args.shims/"drm-uapi/drm.h",
                        args.shims/"freedreno/ir3/ir3_compiler.h"]:
        require(path.is_file(), f"missing build input {path}")
    if args.classic_ld:
        from check_native_link import archives
        from probe_classic import FRAMEWORKS, LIBS, import_root
        from probe_cache_stubs import inspect
        require(archives(args.mesa_ios) == libs, "unexpected archive list")
        require((sdk/"usr/include/c++/v1/vector").is_file(), "missing SDK libc++")
    require(len(sources) == 34 and len({p.stem for p in sources}) == 34, "unexpected source set")

    rgha = stage_rgha(root, getattr(args, "rgha_air", None))
    if getattr(args, "render_postflush", False):
        rgha.append("-DROTHKO_RENDER_POSTFLUSH=1")

    def compile_one(src):
        flags = compile_args(root, args.mesa, args.generated or args.mesa_ios, args.shims, sdk, src)
        cmd = [args.cc if src.suffix == ".c" else args.cxx, *rgha]
        if args.classic_ld and src.suffix != ".c":
            cmd += ["-nostdinc++", "-isystem", sdk/"usr/include/c++/v1"]
        subprocess.run([*cmd, *flags], check=True)
        with flags[-1].open("rb") as f:
            require(struct.unpack("<4I", f.read(16)) == (0xfeedfacf, 0x100000c, 0x80000002, 1),
                    "expected a versioned arm64e object")
        return flags[-1]

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        objects = list(pool.map(compile_one, sources))
    bundle = root / (NAME+".bundle")
    bundle.mkdir()
    binary = bundle / NAME
    shutil.copyfile(root/"objc"/NAME/"Info.plist", bundle/"Info.plist")
    if args.classic_ld:
        # This ld64 build has no TAPI reader. Compile against the real framework
        # headers, then link against the exact install names from the device cache.
        target = [args.classic_ld, "-arch", "arm64e", "-platform_version", "ios", "27.2", "27.2"]
        with tempfile.TemporaryDirectory(dir=root) as tmp:
            imports = Path(tmp)
            import_root(args.stubs, args.cc, target, imports)
            link = [*target, "-syslibroot", imports, "-L"+str(imports/"usr/lib"),
                    "-F"+str(imports/"System/Library/Frameworks"), "-bundle", "-fixup_chains",
                    "-dead_strip", "-undefined", "error", "-o", binary, *objects, *libs,
                    *["-l"+name for name in LIBS]]
            for name in FRAMEWORKS:
                link += ["-framework", name]
            subprocess.run(link, check=True)
        require(inspect(binary.read_bytes()) == 0x80000002, "unexpected arm64e subtype")
    else:
        subprocess.run([args.cxx, "-target", TARGET, "-isysroot", sdk, "-bundle", "-Wl,-fixup_chains",
                        "-Wl,-dead_strip", "-Wl,-undefined,error", "-o", binary, *objects, *libs,
                        "-framework", "Foundation", "-framework", "CoreFoundation",
                        "-framework", "Metal", "-framework", "IOSurface", "-lobjc", "-lz"], check=True)
    with binary.open("rb") as f:
        require(struct.unpack("<4I", f.read(16)) == (0xfeedfacf, 0x100000c, 0x80000002, 8),
                "expected an arm64e MH_BUNDLE")
    symbols = subprocess.check_output([args.nm_tool, "-gU", binary], text=True)
    require("_OBJC_CLASS_$_"+NAME+"Device" in symbols.split(), "principal class not exported")
    shutil.copytree(bundle, args.output)
    print("Linked bundle only. Signing, guest installation and system loading are separate.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nm", type=Path, required=True, help="NativeMaliMetal git repository")
    parser.add_argument("--check-sources", action="store_true")
    parser.add_argument("--render-postflush", action="store_true",
                        help="experimentally clean L2/LSC and wait at G720 render completion")
    parser.add_argument("--rgha-air", type=Path, help="timed RGhA presentation test, pinned v12 AIR bitcode")
    for key in ("sdk", "mesa", "mesa-ios", "shims", "output"):
        parser.add_argument("--"+key, type=Path)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--nm-tool", default="llvm-nm")
    parser.add_argument("--classic-ld", type=Path, help="classic ld64 without TAPI support")
    parser.add_argument("--stubs", type=Path, help="private 24B156 import stubs for --classic-ld")
    parser.add_argument("--generated", type=Path, help="separate Mesa generated header tree")
    parser.add_argument("--jobs", type=int, default=1)
    args = parser.parse_args()
    if bool(args.classic_ld) != bool(args.stubs):
        parser.error("use --classic-ld and --stubs together")
    if not 1 <= args.jobs <= 64:
        parser.error("use 1..64 compiler workers")
    if not args.check_sources and not all((args.sdk,args.mesa,args.mesa_ios,args.shims,args.output)):
        parser.error("building requires --sdk, --mesa, --mesa-ios, --shims and --output")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        files = stage(args.nm.resolve(), root)
        if args.check_sources:
            stage_rgha(root, args.rgha_air)
            for src in files:
                flags = compile_args(root, root, root, root, root, src)
                require(TARGET in flags and "-DPAN_ARCH=12" in flags and "-DNM_TARGET_IOS_24B156=1" in flags and
                        "-DROTHKO_SHARED_SYNC=1" in flags and
                        ("-fobjc-arc" in flags) == (src.suffix == ".mm"), "target flags")
            print(f"Source check only. {PATCH_COUNT} patches, 30 native and four Objective-C++ units, G720 v12.")
            return
        build_bundle(args, root, files)


if __name__ == "__main__":
    main()
