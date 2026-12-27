"""F03 and F04 early-boot diagnostics for the local K70U development kernel only."""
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


VM_SITES = (
    (0x3de1294, 0x14000001, "MAPPED"),
    (0x44b4f98, 0x97e47fd3, "VMINIT"),
    (0x3dd4fcc, 0x97ff6b7d, "VMENTR"),
    (0x3dd5044, 0x97ffa50f, "VMPHYS"),
    (0x3dd5220, 0x9414c302, "VMSEGS"),
    (0x3dd54cc, 0x9419c412, "VMFILE"),
    (0x3dd5720, 0x97fd4c71, "VMPAGE"),
    (0x3dd5804, 0x97fffb63, "VMPROT"),
    (0x3dd594c, 0x940f9c81, "VMSORT"),
    (0x3dd5998, 0x940044b6, "SWITCH"),
    (0x44b4fb0, 0x97fe464b, "VMDONE"),
    (0x44b4fb4, 0x97fe4d32, "SERIAL"),
    (0x44b4fc0, 0x97ffdc6d, "SEREND"),
    (0x44b4fcc, 0x97fe4ce0, "KPRINT"),
    (0x44b50ec, 0x97fe4a45, "CONSOL"),
    (0x44b50f4, 0x97fe4433, "CONEND"),
    (0x44b5110, 0x97fe492d, "PEPOST"),
    (0x44b512c, 0x97e4bfc3, "CPUPIO"),
    (0x44b5134, 0x97e46df3, "TIMER!"),
    (0x44b514c, 0x97e4c531, "FIQINI"),
    (0x44b5150, 0x97e3eb1c, "FIQEND"),
    (0x44b516c, 0x97e4ba7d, "MACHIN"),
    (0x3de3b6c, 0x97fffee9, "CONFIG"),
    (0x3de3b84, 0x17f87f88, "KSTART"),
)
IO_MAP = 0x3de517c
MAP_CALL = PAD + 0x8b0


def validate_vm(kernel, native):
    import capstone
    import re

    def matched(at, n):
        src = NATIVE + at - ENTRY
        require(kernel[at:at+n] == native[src:src+n], "unmatched kernel helper")
    matched(IO_MAP, 16)
    require(kernel[IO_MAP:IO_MAP+16] == bytes.fromhex("e20080526300805204008052b9c7ff17"),
            "expected ml_io_map")
    # x28 is not referenced after arm_vm_init through the machine_startup
    # tail branch. C callees must preserve it under the arm64 kernel ABI.
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, 0)
    for start, end in ((0x44b4f9c, 0x44b5170), (0x3de3b60, 0x3de3b88)):
        seen = 0
        for ins in cs.disasm(kernel[start:end], start):
            require(not re.search(r"\b[wx]28\b", ins.op_str), "x28 is live")
            seen += ins.size
        require(seen == end-start, "undecoded startup code")


def trace(kernel, native, zig, *, vm=False):
    validate(kernel, native)
    flags = ["-DK70U_F04"] if vm else []
    if vm:
        validate_vm(kernel, native)
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp)/"f03.o", Path(tmp)/"f03.bin"
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c", *flags,
                        Path(__file__).with_suffix(".S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    require(len(code) == 0xa00 and not any(kernel[PAD:PAD+len(code)]) and
            not any(native[NATIVE+PAD-ENTRY:NATIVE+PAD-ENTRY+len(code)]), "startup padding")
    out = bytearray(kernel)
    out[PAD:PAD+len(code)] = code
    if vm:
        require(struct.unpack_from("<I", out, MAP_CALL)[0] == 0x94000000, "map call")
        struct.pack_into("<I", out, MAP_CALL, branch(MAP_CALL, IO_MAP) | (1 << 31))
    tag = "F04" if vm else "F03"
    sites = VM_SITES if vm else SITES
    for i, (site, old, name) in enumerate(sites):
        dest = PAD + (64 if vm else 128)*i
        tail = dest + (44 if vm else 68)
        require(struct.unpack_from("<I", kernel, site)[0] == old and
                struct.unpack_from("<I", native, NATIVE+site-ENTRY)[0] == old and
                out[dest+16:dest+32] == f"K70U-{tag}:{name}\n".encode() and
                struct.unpack_from("<I", out, tail)[0] == 0x14000000, "site mismatch " + name)
        link = old >> 26 == 0x25
        resume = site + 4
        if link or (vm and i > 0):
            require(link or old >> 26 == 5, "expected B or BL")
            resume = site + (((old & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4
        struct.pack_into("<I", out, site, branch(site, dest) | (int(link) << 31))
        struct.pack_into("<I", out, tail, branch(tail, resume))
    return bytes(out)
