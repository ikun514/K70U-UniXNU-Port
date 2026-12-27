"""F03 early-boot diagnostics for the local K70U development kernel only."""
from pathlib import Path
import struct
import subprocess
import tempfile

from f02_trace import ENTRY, NATIVE, PAD, branch, validate
from strict_fileset import require

# The first three tail branches replay the displaced operation in assembly.
# The remaining markers precede existing calls, retaining the exact LR.
SITES = (
    (0x3de1294, 0x14000001, "MAPPED"),
    (0x3de1448, 0x8b160280, "MMU-ON"),
    (0x44b462c, 0xaa0003f3, "HIGHVA"),
    (0x44b4bec, 0x97fe45b9, "HEADER"),
    (0x44b4c2c, 0x97f8d8d5, "SIGNIN"),
    (0x44b4c40, 0x97dd3ffd, "KCDONE"),
    (0x44b4c8c, 0x97fe4a4e, "PEINIT"),
    (0x44b4c90, 0x97e4cc05, "PEDONE"),
    (0x44b4d60, 0x97e4bd30, "TOPOIN"),
    (0x44b4dfc, 0x97e46c5a, "CPUSET"),
    (0x44b4e0c, 0x97f09c96, "CLOCKD"),
    (0x44b4e18, 0x97e46daa, "CPUINI"),
    (0x44b4e1c, 0x97dcc478, "CPUDON"),
    (0x44b4f98, 0x97e47fd3, "VMINIT"),
)


def trace(kernel, native, zig):
    validate(kernel, native)
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp)/"f03.o", Path(tmp)/"f03.bin"
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c",
                        Path(__file__).with_suffix(".S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    require(len(code) == 0xa00 and not any(kernel[PAD:PAD+len(code)]) and
            not any(native[NATIVE+PAD-ENTRY:NATIVE+PAD-ENTRY+len(code)]), "F03 startup padding")
    out = bytearray(kernel)
    out[PAD:PAD+len(code)] = code
    for i, (site, old, name) in enumerate(SITES):
        dest = PAD + 128*i
        require(struct.unpack_from("<I", kernel, site)[0] == old and
                struct.unpack_from("<I", native, NATIVE+site-ENTRY)[0] == old and
                out[dest+16:dest+32] == f"K70U-F03:{name}\n".encode() and
                struct.unpack_from("<I", out, dest+68)[0] == 0x14000000, "site mismatch " + name)
        link = i >= 3
        resume = site + 4
        if link:
            require(old >> 26 == 0x25, "expected BL")
            resume = site + (((old & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4
        struct.pack_into("<I", out, site, branch(site, dest) | (int(link) << 31))
        struct.pack_into("<I", out, dest+68, branch(dest+68, resume))
    return bytes(out)
