"""F03 to F05 early-boot diagnostics for the local K70U development kernel only."""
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
BOOT_SITES = (
    (0x3c039cc, 0x97ff8049, "KBEGIN"),
    (0x3c039d8, 0x940001d7, "SCALE!"),
    (0x3c03a1c, 0x9422b149, "MEMINI"),
    (0x44aff68, 0x940008d4, "VMPAGE"),
    (0x44aff78, 0x97fff6c0, "ZONEIN"),
    (0x44aff88, 0x94000774, "OBJECT"),
    (0x44aff8c, 0x97e22605, "RETIRE"),
    (0x44aff9c, 0x9400053c, "MAPINI"),
    (0x44affb0, 0x94000425, "KMEMIN"),
    (0x44affb8, 0x97fff06f, "KMSUB!"),
    (0x44affc8, 0x97ffff73, "FAULT!"),
    (0x44affd0, 0x97fff069, "VMSUB!"),
    (0x3c03a9c, 0x94023edd, "MEMEND"),
    (0x3c03aa4, 0x9422a1b4, "OSLOG!"),
    (0x3c03bb8, 0x9406755a, "CONSIN"),
    (0x3c03bf4, 0x97fd7d3e, "SHOTIN"),
    (0x3c03c30, 0x942115de, "MACINI"),
    (0x3c03c38, 0x9422a14f, "IPCINI"),
    (0x3c03cac, 0x940721be, "MAPPRM"),
    (0x3c03ce8, 0x94077e9d, "MCHINI"),
    (0x3c03d24, 0x9400627d, "THRTPL"),
    (0x3c03d60, 0x97fe9642, "CLOCK!"),
    (0x3c03d9c, 0x94008db9, "GROUP!"),
    (0x3c03e14, 0x9415811c, "CSINIT"),
    (0x3c03e5c, 0x94001296, "TASKIN"),
    (0x3c03e98, 0x94006223, "THRINI"),
    (0x3c03f10, 0x94134c4a, "WORKQ!"),
    (0x3c03f88, 0x94042032, "PAGEWK"),
    (0x3c04004, 0x97fec86e, "EXCEPT"),
    (0x3c0409c, 0x94006914, "CREATE"),
    (0x3c040b0, 0x94079ffa, "THROK!"),
    (0x3c04110, 0x940001c0, "CONTXT"),
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x3c04338, 0x97ffcaae, "IDLETH"),
    (0x3c04374, 0x97ffcaec, "SCHED!"),
    (0x3c043b0, 0x940064ee, "DAEMON"),
    (0x3c043b8, 0x94229f6f, "THRCAL"),
    (0x3c04438, 0x940719f8, "ADJUST"),
    (0x3c04474, 0x97fe9e1e, "CLKSVC"),
    (0x3c044d0, 0x94229f29, "SYSCTL"),
    (0x3c04554, 0x94210b02, "IOKIT!"),
    (0x3c04560, 0x94229f05, "IONEXT"),
    (0x3c04578, 0x940680e7, "SCREEN"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
    (0x3c04674, 0x9415786b, "TRUST!"),
    (0x3c04680, 0x94229ebd, "LOADTC"),
    (0x3c046bc, 0x941bd8d0, "KEXTS!"),
    (0x3c046fc, 0x94077d35, "LOCKDN"),
    (0x3c047ac, 0x97ffb55e, "UNBIND"),
    (0x3c047b4, 0x94049779, "VMFIN!"),
)
IO_MAP = 0x3de517c
MAP_CALL = PAD + 0x8b0


def validate_vm(kernel, native, boot):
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
    ranges = ((0x44b4f9c, 0x44b5170), (0x3de3b60, 0x3de3b88))
    if boot:
        ranges = ((0x3c039a4, 0x3c04114), (0x44aff40, 0x44b0004), (0x3c042b8, 0x3c04810))
    for start, end in ranges:
        seen = 0
        for ins in cs.disasm(kernel[start:end], start):
            require(not re.search(r"\b[wx]28\b", ins.op_str), "x28 is live")
            seen += ins.size
        require(seen == end-start, "undecoded startup code")


def trace(kernel, native, zig, *, vm=False, boot=False):
    validate(kernel, native)
    require(not (boot and vm), "choose one diagnostic mode")
    flags = ["-DK70U_F05"] if boot else ["-DK70U_F04"] if vm else []
    if vm or boot:
        validate_vm(kernel, native, boot)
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
    if vm or boot:
        require(struct.unpack_from("<I", out, MAP_CALL)[0] == 0x94000000, "map call")
        struct.pack_into("<I", out, MAP_CALL, branch(MAP_CALL, IO_MAP) | (1 << 31))
    tag = "F05" if boot else "F04" if vm else "F03"
    sites = BOOT_SITES if boot else VM_SITES if vm else SITES
    for i, (site, old, name) in enumerate(sites):
        dest = PAD + (40 if boot else 64 if vm else 128)*i
        tail = dest + (36 if boot else 44 if vm else 68)
        require(struct.unpack_from("<I", kernel, site)[0] == old and
                struct.unpack_from("<I", native, NATIVE+site-ENTRY)[0] == old and
                out[dest+16:dest+32] == f"K70U-{tag}:{name}\n".encode() and
                struct.unpack_from("<I", out, tail)[0] == 0x14000000, "site mismatch " + name)
        link = old >> 26 == 0x25
        require(not boot or link, "F05 requires a call")
        resume = site + 4
        if link or (vm and i > 0):
            require(link or old >> 26 == 5, "expected B or BL")
            resume = site + (((old & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4
        struct.pack_into("<I", out, site, branch(site, dest) | (int(link) << 31))
        struct.pack_into("<I", out, tail, branch(tail, resume))
    return bytes(out)
