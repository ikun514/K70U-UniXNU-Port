# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Probe all nine cache stubs without installing or executing the output."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from cache_stubs import FRAMEWORKS, LIBS, libraries, pair, require, string

SYMBOLS = ("_MTLCreateSystemDefaultDevice", "_IOSurfaceCreate", "_IOServiceMatching",
           "_CFRelease", "_objc_msgSend", "_NSLog", "_malloc", "_compress", "__Znwm")


def inspect(data):
    magic, cpu, subtype, kind, count, size = struct.unpack_from("<6I",data)
    require((magic,cpu,kind)==(0xfeedfacf,0x100000c,8),"expected a 64-bit ARM Mach-O bundle")
    at = 32
    names = set()
    for _ in range(count):
        cmd,n = pair(data,at)
        require(8<=n<=len(data)-at,"invalid command")
        if cmd==12:
            names.add(string(data[at:at+n],pair(data,at+8)[0]))
        at += n
    require(at==size+32 and names=={p for p,_ in libraries()},"dylib install names differ")
    return subtype


def probe(sdk,zig,lld,require_e=True,classic=False):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp)/"probe.s"
        obj = src.with_suffix(".o")
        out = src.with_suffix(".bundle")
        src.write_text(".data\n.globl _test\n.p2align 3\n_test:\n.quad "+", ".join(SYMBOLS)+"\n","ascii")
        subprocess.run([zig,"-cc1as","-triple","arm64e-apple-ios27.0","-filetype","obj",
                        src,"-o",obj],check=True)
        require(pair(obj.read_bytes(),8)[0]&0xffffff==2,"assembler did not emit arm64e")
        cmd = [lld,*([] if classic else ["-flavor","darwin"]),"-arch","arm64e","-platform_version","ios","27.0","27.2",
               "-syslibroot",sdk,"-L",sdk/"usr/lib","-F",sdk/"System/Library/Frameworks",
               "-bundle","-undefined","error","-o",out,obj,*["-l"+name for name in LIBS]]
        for name in FRAMEWORKS:
            cmd.extend(["-framework",name])
        subprocess.run(cmd,check=True)
        subtype = inspect(out.read_bytes())
        print(f"Nine imports resolved. Output CPU subtype {subtype:#x}")
        require(not require_e or subtype & 0xffffff == 2,"linker did not preserve arm64e")


if __name__=="__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("zig")
    parser.add_argument("lld", help="multi-flavor LLD executable")
    parser.add_argument("--classic", action="store_true", help="invoke ld64 directly")
    parser.add_argument("--imports-only", action="store_true", help="report but do not require arm64e")
    args = parser.parse_args()
    try:
        probe(args.sdk,args.zig,args.lld,not args.imports_only,args.classic)
    except ValueError as e:
        parser.error(str(e))
