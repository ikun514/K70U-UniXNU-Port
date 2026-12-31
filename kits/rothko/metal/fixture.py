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


def source_over(run, buf, guard):
    # Fill two independent premultiplied images. Include both endpoints
    # and non-opaque destination alpha. Check all bytes after overdispatch.
    expected = bytearray(ctypes.sizeof(buf))
    for y in range(24):
        for column in (0, 17):
            buf[y*18+column] = guard
            struct.pack_into("<Q", expected, y*144+column*8, guard)
    for y in range(12):
        for x in range(32):
            i = y*32+x
            a, b = i % 256, (i*79+255) % 256
            fg = bytes((a, i*31 % (a+1), 0, a))
            bg = bytes((i*17 % (b+1), b, (i*53+1) % (b+1), b))
            dst = y*144+8+x*4
            src = dst+12*144
            ctypes.memmove(ctypes.addressof(buf)+dst, bg, 4)
            ctypes.memmove(ctypes.addressof(buf)+src, fg, 4)
            expected[src:src+4] = fg
            expected[dst:dst+4] = bytes(f+(v*(255-a)+127)//255 for f, v in zip(fg, bg))
    for y in range(28):
        for x in range(24):
            run(buf, x, y)
    if bytes(buf) != expected:
        raise ValueError("source-over output, foreground or guard mismatch")
    result = bytes(buf)[:24*144]
    # Exhaust the rounded product in every lane, also testing carries at
    # maximum premultiplied foreground. Keep the exported fixture intact.
    for alpha in range(256):
        for value in range(256):
            buf[1] = value * 0x0101010101010101
            buf[217] = alpha * 0x0101010101000000
            run(buf, 0, 0)
            scaled = (value*(255-alpha)+127)//255
            if buf[1] != buf[217] + scaled * 0x0101010101010101:
                raise ValueError(f"source-over rounding mismatch at {alpha}, {value}")
    return result


def reference(source, blend=False, over=False):
    llvm.initialize()
    llvm.initialize_native_target()
    llvm.initialize_native_asmprinter()
    target = llvm.Target.from_default_triple().create_target_machine()
    wrapper = """
define void @run(<2 x i32> addrspace(1)* %p, i32 %x, i32 %y) {
  %lo = insertelement <2 x i32> undef, i32 %x, i32 0
  %id = insertelement <2 x i32> %lo, i32 %y, i32 1
  call void @rothko_tile(<2 x i32> addrspace(1)* %p, <2 x i32> %id)
  ret void
}
""".replace("rothko_tile", "rothko_over" if over else "rothko_blend" if blend else "rothko_tile")
    wrapped = assemble(source + wrapper)
    wrapped.triple = llvm.get_default_triple()
    with llvm.create_mcjit_compiler(wrapped, target) as engine:
        entry = engine.get_function_address("run")
        if not entry:
            raise RuntimeError("missing fixture entry")
        run = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32)(entry)
        # Include space for a stray extra workgroup in the host probe.
        buf = (ctypes.c_uint64 * (30 * 18))()
        guard = 0x5a96c33c6996a55a
        if over:
            return source_over(run, buf, guard)
        expected = bytearray()
        for y in range(24):
            buf[y*18] = buf[y*18+17] = guard
            expected.extend(struct.pack("<Q", guard))
            for x in range(32):
                pixel = (240-y*8, y*10, x*8, 255)
                if blend:
                    bg = (31, 65, 217, 255) if (x//4 ^ y//4) & 1 else (206, 154, 24, 255)
                    ctypes.memmove(ctypes.addressof(buf) + y*144 + 8 + 4*x, bytes(bg), 4)
                    pixel = tuple((a+b)//2 for a, b in zip(pixel, bg))
                expected.extend(pixel)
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
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--over", action="store_true", help="compose two premultiplied BGRA8 images")
    mode.add_argument("--blend", action="store_true", help="average the gradient with a prefilled opaque checkerboard")
    args = parser.parse_args()
    source = Path(__file__).with_name("over.ll" if args.over else "blend.ll" if args.blend else "tile.ll").read_text(encoding="ascii")
    bitcode = assemble(source).as_bitcode()
    image = reference(source, args.blend, args.over)
    with args.bitcode.open("xb") as f:
        f.write(bitcode)
    with args.bgra.open("xb") as f:
        f.write(image)
    print("LLVM tile and overdispatch checks passed")
