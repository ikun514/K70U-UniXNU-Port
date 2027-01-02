#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify N12 AIR bitcode against convertRghaRow on the host."""
from pathlib import Path
import subprocess
import sys
import tempfile

from llvmlite import binding as llvm
from fixture import assemble

HERE = Path(__file__).resolve().parent
WRAPPER = """
define void @run_pixel(<2 x i32> addrspace(1)* %s, i32 addrspace(1)* %d,
                       i32 addrspace(1)* %l, <2 x i32> addrspace(1)* %p, i32 %x, i32 %y) {
  %lo = insertelement <2 x i32> undef, i32 %x, i32 0
  %gid = insertelement <2 x i32> %lo, i32 %y, i32 1
  call void @rothko_rgha(<2 x i32> addrspace(1)* %s, i32 addrspace(1)* %d,
                         i32 addrspace(1)* %l, <2 x i32> addrspace(1)* %p, <2 x i32> %gid)
  ret void
}
"""


def main(out, cxx):
    if llvm.llvm_version_info[0] != 14:
        raise ValueError("use typed pointers with llvmlite 0.43 and LLVM 14")
    llvm.initialize()
    llvm.initialize_native_target()
    llvm.initialize_native_asmprinter()
    source = (HERE / "rgha.ll").read_text(encoding="utf8")
    bitcode = assemble(source).as_bitcode()
    host = assemble(source + WRAPPER)
    host.triple = llvm.get_default_triple()
    machine = llvm.Target.from_default_triple().create_target_machine(reloc="pic", codemodel="small")
    with tempfile.TemporaryDirectory() as folder:
        obj, exe = Path(folder) / "rgha.o", Path(folder) / "rgha.exe"
        obj.write_bytes(machine.emit_object(host))
        subprocess.run([*cxx, "-std=c++20", "-O2", "-UNDEBUG", "-Wall", "-Wextra",
                        "-Werror", HERE / "test_rgha.cpp", obj, "-o", exe], check=True)
        subprocess.run([exe], check=True)
    with out.open("xb") as f:
        f.write(bitcode)
    print("PASS host AIR body, 3 full N12 frames, all half encodings, guards and invalid ranges")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("test_rgha.py OUTPUT.bc CXX [FLAGS...]")
    main(Path(sys.argv[1]), sys.argv[2:])
