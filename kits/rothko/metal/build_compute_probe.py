# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile and inspect the unsigned arm64e offscreen probe with the v12 headers."""
import argparse
import json
import re
import runpy
from pathlib import Path
import struct
import subprocess
import tempfile

from cache_stubs import require, string
from probe_classic import import_root

HERE = Path(__file__).resolve().parent
VERSION = (27 << 16) | (2 << 8)


def inspect_compute(data):
    require(len(data) >= 32, "short Mach-O header")
    magic,cpu,subtype,kind,count,span,flags,_ = struct.unpack_from("<8I",data)
    require((magic,cpu,subtype,kind)==(0xfeedfacf,0x100000c,0x80000002,2) and flags & 0x200000,
            "expected versioned arm64e PIE")
    at = 32
    libs,versions,entries = [],[],[]
    require(at+span <= len(data), "short command table")
    for _ in range(count):
        require(at+8 <= 32+span, "short command")
        cmd,n = struct.unpack_from("<II",data,at)
        require(n>=8 and n%8==0 and at+n<=32+span, "invalid command size")
        if cmd==0xc:
            require(n>=24, "short dylib command")
            off, = struct.unpack_from("<I",data,at+8)
            require(24<=off<n, "bad install name")
            libs.append(string(data[at:at+n],off))
        elif cmd==0x32:
            require(n>=24, "short version command")
            versions.append(struct.unpack_from("<III",data,at+8))
        elif cmd==0x80000028:
            require(n==24, "bad LC_MAIN")
            entries.append(struct.unpack_from("<Q",data,at+8)[0])
        elif cmd in (0x80000018,0x8000001f,0x80000023,0x20,0x8000001c,0x1d):
            raise ValueError("unexpected dependency, runpath or signature")
        at += n
    require(at==32+span and versions==[(2,VERSION,VERSION)], "expected iOS 27.2")
    require(len(entries)==1 and at<=entries[0]<len(data), "invalid entry point")
    require(sorted(libs)==["/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
                           "/System/Library/Frameworks/IOSurface.framework/IOSurface",
                           "/usr/lib/libSystem.B.dylib","/usr/lib/libc++.1.dylib"],
            "unexpected probe dependencies")


def app_targets():
    # Keep the mobile query scope identical to the offline APFS audit.
    apps = runpy.run_path(str(HERE.parents[2] / "scripts/entry/check_varstore.py"))["FULL_SYSTEM_APPS"]
    require(len(apps) == len({row[0] for row in apps.values()}) == 52, "expected 52 distinct apps")
    rows = []
    for name, (identifier, _, _) in sorted(apps.items()):
        require(re.fullmatch(r"[A-Za-z0-9 ]+", name) and
                re.fullmatch(r"com\.apple\.[A-Za-z0-9.-]+", identifier), "unexpected app identity")
        rows.append("{" + json.dumps(identifier) + ", " + json.dumps("/Applications/"+name+".app") + "},")
    return "\n".join(rows)+"\n"


def build(args):
    require(not args.output.exists() and not args.output.resolve().is_relative_to(HERE.parents[2]),
            "choose a new output outside the repository")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        obj = root/"smoke.o"
        exe = root/"smoke"
        includes = [args.nm/name/"include" for name in
                    ("runtime","compiler","cache","csf-mali","air-to-nir")]
        icon = root/"icon.o"
        inventory = root/"apps.o"
        (root/"RothkoAppTargets.inc").write_text(app_targets(), encoding="ascii")
        common = [args.cxx,"-target","arm64e-apple-ios27.2","-Os","-DROTHKO_ICON_EMBEDDED"]
        subprocess.run([*common,"-x","c","-std=c11","-nostdlibinc","-isystem",args.darwin,
                        "-c",HERE/"icon_context.c","-o",icon],check=True)
        subprocess.run([*common,"-x","c","-std=c11","-nostdlibinc","-isystem",args.darwin,
                        "-I"+str(root),"-c",HERE/"app_state.c","-o",inventory],check=True)
        cmd = [*common,"-std=c++20",
               "-nostdlibinc","-nostdinc++","-isystem",args.libcxx,"-isystem",args.darwin,
               "-D_LIBCPP_ABI_NAMESPACE=__1","-D_LIBCPP_ABI_VERSION=1",
               "-DPAN_ARCH=12","-DNM_TARGET_IOS_24B156=1",
               "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE",
               "-D_LIBCPP_PSTL_CPU_BACKEND_SERIAL=1",
               "-I"+str(HERE.parents[2]/"drivers/RothkoMaliCsf"),
               *["-I"+str(i) for i in includes],"-c",HERE/"compute_backend_smoke.cpp","-o",obj]
        if args.rgha:
            require(args.rgha.name == "RothkoRgha.inc" and args.rgha.is_file(),
                    "generate RothkoRgha.inc with test_rgha_csf first")
            cmd.extend(["-DROTHKO_RGHA", "-I"+str(args.rgha.resolve().parent)])
        if args.triangle:
            require(args.triangle.name == "RothkoTriangle.inc" and args.triangle.is_file(),
                    "generate RothkoTriangle.inc with the v12 host compiler first")
            cmd.extend(["-DROTHKO_TRIANGLE", "-I"+str(args.triangle.resolve().parent)])
        subprocess.run(cmd,check=True)
        require(struct.unpack_from("<4I",obj.read_bytes())==(0xfeedfacf,0x100000c,0x80000002,1),
                "expected a versioned arm64e object")
        target = [args.ld,"-arch","arm64e","-platform_version","ios","27.2","27.2"]
        import_root(args.stubs,args.clang,target,root)
        subprocess.run([*target,"-syslibroot",root,"-L"+str(root/"usr/lib"),
                        "-F"+str(root/"System/Library/Frameworks"),"-undefined","error","-pie",
                        "-o",exe,obj,icon,inventory,"-lSystem","-lc++","-framework","CoreFoundation",
                        "-framework","IOSurface"],check=True)
        data = exe.read_bytes()
        inspect_compute(data)
        with args.output.open("xb") as f:
            f.write(data)
        print(f"Unsigned arm64e iOS 27.2 probe, {len(data)} bytes, four expected dependencies")


if __name__=="__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("stubs","nm","libcxx","darwin","output"):
        p.add_argument("--"+name,type=Path,required=True)
    for name in ("clang","cxx","ld"):
        p.add_argument("--"+name,required=True)
    p.add_argument("--triangle", type=Path)
    p.add_argument("--rgha", type=Path)
    build(p.parse_args())
