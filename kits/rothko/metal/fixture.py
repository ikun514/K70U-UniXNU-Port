# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Assemble the fixed AIR fixture and independently execute its LLVM body on the host."""
import argparse
import ctypes
from pathlib import Path
import struct

from llvmlite import binding as llvm


def assemble(source):
    module = llvm.parse_assembly(source)
    module.verify()
    return module


def reference(source):
    llvm.initialize()
    llvm.initialize_native_target()
    llvm.initialize_native_asmprinter()
    target = llvm.Target.from_default_triple().create_target_machine()
    wrapped = assemble(source + """
define void @run(<2 x i32> addrspace(1)* %p, i32 %x, i32 %y) {
  %lo = insertelement <2 x i32> undef, i32 %x, i32 0
  %id = insertelement <2 x i32> %lo, i32 %y, i32 1
  call void @rothko_tile(<2 x i32> addrspace(1)* %p, <2 x i32> %id)
  ret void
}
""")
    wrapped.triple = llvm.get_default_triple()
    with llvm.create_mcjit_compiler(wrapped, target) as engine:
        entry = engine.get_function_address("run")
        if not entry:
            raise RuntimeError("missing fixture entry")
        run = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32)(entry)
        # Include space for a stray extra workgroup in the host probe.
        buf = (ctypes.c_uint64 * (30 * 18))()
        guard = 0x5a96c33c6996a55a
        expected = bytearray()
        for y in range(24):
            buf[y*18] = buf[y*18+17] = guard
            expected.extend(struct.pack("<Q", guard))
            for x in range(32):
                expected.extend((240-y*8, y*10, x*8, 255))
            expected.extend(struct.pack("<Q", guard))
        for y in range(28):
            for x in range(24):
                run(buf, x, y)
        if bytes(buf) != expected + bytes(ctypes.sizeof(buf) - len(expected)):
            raise ValueError("AIR body disagrees with the padded BGRA8 reference")
        return bytes(buf)[:len(expected)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bitcode", type=Path)
    parser.add_argument("bgra", type=Path)
    args = parser.parse_args()
    source = Path(__file__).with_name("tile.ll").read_text(encoding="ascii")
    bitcode = assemble(source).as_bitcode()
    image = reference(source)
    with args.bitcode.open("xb") as f:
        f.write(bitcode)
    with args.bgra.open("xb") as f:
        f.write(image)
    print("LLVM tile and overdispatch checks passed")
