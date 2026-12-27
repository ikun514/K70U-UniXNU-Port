"""Pre-MMU MT6989 clock observation, on the F20 development path."""
from pathlib import Path
import struct
import subprocess
import tempfile

from f02_trace import ENTRY, NATIVE, PAD, SITES, branch
from f03_trace import SELECTOR_SITES, trace as selector
from strict_fileset import require


def trace(kernel, native, zig, *, power=False, refclk=False):
    # Preserve the F20 selector, scheduling and later diagnostic sites.
    out = bytearray(selector(kernel, native, zig, dt=True, dt_tag="F20"))
    offset, length, version = (0x500, 0x380, b"22") if power else (0xa00, 256, b"21")
    if refclk:
        require(power, "F23 needs the F22 clock and power checks")
        version = b"23"
    at = PAD + offset
    start = NATIVE + at - ENTRY
    require(not any(out[at:at+length]) and not any(native[start:start+length]), "occupied handoff slot")
    markers = out[PAD:PAD+0xa00]
    for old, new, count in ((b"K70U-F20:", b"K70U-F21:", len(SELECTOR_SITES)),
                            (b"K70U20P:", b"K70U21P:", 1), (b"F20:S00:", b"F21:S00:", 1)):
        require(markers.count(old) == count, "unexpected F20 trace labels")
        markers = markers.replace(old, new.replace(b"21", version))
    out[PAD:PAD+0xa00] = markers
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp)/"clocks.o", Path(tmp)/"clocks.bin"
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c",
                        *(["-DK70U_F23"] if refclk else []),
                        Path(__file__).with_name("f22_trace.S" if power else "f21_trace.S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    site, old = SITES[0]
    require(len(code) == length and struct.unpack_from("<I", code, length-4)[0] == 0x14000000 and
            struct.unpack_from("<I", out, site)[0] == old == 0xd2800000, "handoff branch layout")
    out[at:at+length] = code
    struct.pack_into("<I", out, site, branch(site, at))
    struct.pack_into("<I", out, at+length-4, branch(at+length-4, site+4))
    return bytes(out)
