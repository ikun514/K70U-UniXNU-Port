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


def band_source(source):
    """Specialize the same arithmetic for the full 1220-pixel N12 row."""
    for old, new in (("rothko_over", "rothko_band"),
                     ("Launch 16x12", "Launch 616x12"),
                     ("row pitch 144", "row pitch 4896"),
                     ("icmp ult i32 %x, 16", "icmp ult i32 %x, 610"),
                     ("mul i32 %y, 18", "mul i32 %y, 612"),
                     ("add i32 %idx, 216", "add i32 %idx, 7344")):
        if source.count(old) != (2 if old == "rothko_over" else 1):
            raise ValueError("unexpected source-over template")
        source = source.replace(old, new)
    return source


def source_over(run, buf, guard, width=32):
    pairs = width//2
    pitch = pairs+2
    stride = 8*pitch
    # Fill two independent premultiplied images. Include both endpoints
    # and non-opaque destination alpha. Check all bytes after overdispatch.
    expected = bytearray(ctypes.sizeof(buf))
    for y in range(24):
        for column in (0, pitch-1):
            buf[y*pitch+column] = guard
            struct.pack_into("<Q", expected, y*stride+column*8, guard)
    for y in range(12):
        for x in range(width):
            i = y*width+x
            a, b = i % 256, (i*79+255) % 256
            fg = bytes((a, i*31 % (a+1), 0, a))
            bg = bytes((i*17 % (b+1), b, (i*53+1) % (b+1), b))
            dst = y*stride+8+x*4
            src = dst+12*stride
            ctypes.memmove(ctypes.addressof(buf)+dst, bg, 4)
            ctypes.memmove(ctypes.addressof(buf)+src, fg, 4)
            expected[src:src+4] = fg
            expected[dst:dst+4] = bytes(f+(v*(255-a)+127)//255 for f, v in zip(fg, bg))
    for y in range(28):
        for x in range(((pairs+7)//8+1)*8):
            run(buf, x, y)
    if bytes(buf) != expected:
        raise ValueError("source-over output, foreground or guard mismatch")
    result = bytes(buf)[:24*stride]
    # Exhaust the rounded product in every lane, also testing carries at
    # maximum premultiplied foreground. Keep the exported fixture intact.
    for alpha in range(256):
        for value in range(256):
            buf[1] = value * 0x0101010101010101
            buf[12*pitch+1] = alpha * 0x0101010101000000
            run(buf, 0, 0)
            scaled = (value*(255-alpha)+127)//255
            if buf[1] != buf[12*pitch+1] + scaled * 0x0101010101010101:
                raise ValueError(f"source-over rounding mismatch at {alpha}, {value}")
    return result


def reference(source, blend=False, over=False, band=False):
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
""".replace("rothko_tile", "rothko_band" if band else "rothko_over" if over else "rothko_blend" if blend else "rothko_tile")
    wrapped = assemble(source + wrapper)
    wrapped.triple = llvm.get_default_triple()
    with llvm.create_mcjit_compiler(wrapped, target) as engine:
        entry = engine.get_function_address("run")
        if not entry:
            raise RuntimeError("missing fixture entry")
        run = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32)(entry)
        # Include space for a stray extra workgroup in the host probe.
        pitch = 612 if band else 18
        buf = (ctypes.c_uint64 * (30 * pitch))()
        guard = 0x5a96c33c6996a55a
        if over or band:
            return source_over(run, buf, guard, 1220 if band else 32)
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
    mode.add_argument("--band", action="store_true", help="compose a full N12 row band with bounded edge lanes")
    mode.add_argument("--over", action="store_true", help="compose two premultiplied BGRA8 images")
    mode.add_argument("--blend", action="store_true", help="average the gradient with a prefilled opaque checkerboard")
    args = parser.parse_args()
    source = Path(__file__).with_name("over.ll" if args.over or args.band else "blend.ll" if args.blend else "tile.ll").read_text(encoding="ascii")
    if args.band:
        source = band_source(source)
    bitcode = assemble(source).as_bitcode()
    image = reference(source, args.blend, args.over, args.band)
    with args.bitcode.open("xb") as f:
        f.write(bitcode)
    with args.bgra.open("xb") as f:
        f.write(image)
    print("LLVM tile and overdispatch checks passed")
