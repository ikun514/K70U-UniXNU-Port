# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Probe an arm64e link using temporary data-only import libraries for classic ld64."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from cache_stubs import LIBS, FRAMEWORKS, libraries, require, pair
from probe_cache_stubs import SYMBOLS, inspect


def source(text, expected):
    lines = text.splitlines()
    require(f"install-name: '{expected}'" in lines and 'targets: [ arm64e-ios ]' in lines,
            "unexpected stub identity")
    exports = []
    weak = False
    for line in lines:
        if line=="    thread-local-symbols:":
            raise ValueError("TLS needs a typed stub")
        if line=="    weak-symbols:":
            weak = True
        if not line.startswith("      - '"):
            continue
        name = line[9:-1].replace("''","'")
        require(line.endswith("'") and re.fullmatch(r'[^"\\\x00-\x1f\x7f]+',name),
                "unsafe assembler name")
        exports.append(f'.globl "{name}"')
        if weak:
            exports.append(f'.weak_definition "{name}"')
        exports.append(f'"{name}":')
    require(exports,"empty stub")
    return ".data\n"+"\n".join(exports)+"\n.byte 0\n"


def import_root(stubs, clang, target, root):
    obj = root/"names.o"

    def assemble(text):
        src = root/"names.s"
        src.write_text(text,encoding="ascii")
        subprocess.run([clang,"-target","arm64e-apple-ios27.0","-c",src,"-o",obj],check=True)
        require(pair(obj.read_bytes(),8)[0]==0x80000002,"expected versioned arm64e input")

    system = Path("usr/lib/libSystem.tbd")
    kernel = Path("usr/lib/system/libsystem_kernel.tbd")
    deps = [("/usr/lib/system/libsystem_kernel.dylib",kernel)]
    deps += sorted(libraries(),key=lambda item:item[1]!=system)
    for name,rel in deps:
        lib = (root/rel).with_suffix(".dylib" if name.startswith("/usr/lib/") else "")
        lib.parent.mkdir(parents=True,exist_ok=True)
        assemble(source((stubs/rel).read_text("ascii"),name))
        cmd = [*target,"-dylib","-Z","-install_name",name,"-o",lib,obj]
        if rel!=kernel:
            cmd.append((root/(kernel if rel==system else system)).with_suffix(".dylib"))
        subprocess.run(cmd,check=True)

    return assemble


def probe(stubs, clang, ld):
    target = [ld,"-arch","arm64e","-platform_version","ios","27.0","27.2"]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        assemble = import_root(stubs,clang,target,root)
        obj = root/"names.o"
        assemble(".data\n.globl _probe\n.p2align 3\n_probe:\n.quad "+", ".join(SYMBOLS)+"\n")
        out = root/"probe.bundle"
        cmd = [*target,"-syslibroot",root,"-L"+str(root/"usr/lib"),
               "-F"+str(root/"System/Library/Frameworks"),"-bundle","-undefined","error",
               "-o",out,obj,*["-l"+name for name in LIBS]]
        for name in FRAMEWORKS:
            cmd.extend(["-framework",name])
        subprocess.run(cmd,check=True)
        data = out.read_bytes()
        require(inspect(data)==0x80000002,"expected versioned arm64e output")
        print(f"arm64e bundle subtype 0x80000002, {len(data)} bytes, nine install names matched")


if __name__=="__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("stubs",type=Path)
    p.add_argument("clang")
    p.add_argument("ld")
    args = p.parse_args()
    probe(args.stubs,args.clang,args.ld)
