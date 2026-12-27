"""Bounded F02 handoff tracing for the locally built K70U development kernel."""
from pathlib import Path
import struct
import subprocess
import tempfile

from strict_fileset import require

ENTRY = 0x3ddf490
NATIVE = 0x54b490
PAD = 0x3ddf500
SITES = ((0x3de10d4, 0xd2800000), (0x3de1294, 0x14000001))


def branch(src, dst):
    delta = dst - src
    require(delta % 4 == 0 and -(1 << 27) <= delta < 1 << 27, "unreachable trace point")
    return 0x14000000 | ((delta >> 2) & 0x3ffffff)


def assemble(zig):
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp) / "probe.o", Path(tmp) / "probe.bin"
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c",
                        Path(__file__).with_suffix(".S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    require(len(code) == 512 and code.count(b"K70U-F02:") == 2, "probe layout")
    return code


def validate(kernel, native, *, notify=False):
    sizes = (0x592c000, 23773752) if notify else (0x5928000, 23770408)
    require((len(kernel), len(native)) == sizes, "development fileset and native sizes")
    # The larger __LINKEDIT moves __BOOTDATA by one 16 KiB extent.
    boot_delta = 0x20 if notify else 0
    require(struct.unpack_from("<Q", kernel, 0x160)[0] == 0xfffffff00ade3490 and
            struct.unpack_from("<I", kernel, ENTRY)[0] == 0x140006f3, "F01 entry")
    span = SITES[-1][0] + 20 - ENTRY
    # The prelinker relocated five ADRP operands in these two startup pages.
    expected = bytearray(native[NATIVE:NATIVE+span])
    for addr, before, after in ((0x3de1024, 0xd0ffe339, 0xd0fe80b9),
                                (0x3de1084, 0xd0ffe339, 0xd0fe80b9),
                                (0x3de1094, 0xf0004860, 0xf000d9e0 + boot_delta),
                                (0x3de10ac, 0xf0004820, 0xf000d9a0 + boot_delta),
                                (0x3de10f0, 0xf0ffd580, 0xf0fe1d00)):
        require(struct.unpack_from("<I", expected, addr-ENTRY)[0] == before, "unexpected ADRP")
        struct.pack_into("<I", expected, addr-ENTRY, after)
    require(kernel[ENTRY:ENTRY+span] == expected, "not the matched development startup code")
    require(not any(kernel[PAD:PAD+512]), "occupied startup padding")


def trace(kernel, native, zig):
    validate(kernel, native)
    out = bytearray(kernel)
    out[PAD:PAD+512] = assemble(zig)
    for i, (site, instruction) in enumerate(SITES):
        dest = PAD + 256*i
        require(struct.unpack_from("<I", out, site)[0] == instruction and
                struct.unpack_from("<I", out, dest+252)[0] == 0x14000000, "unexpected instruction")
        struct.pack_into("<I", out, site, branch(site, dest))
        struct.pack_into("<I", out, dest+252, branch(dest+252, site+4))
    return bytes(out)
