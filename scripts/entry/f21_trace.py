"""Pre-MMU MT6989 clock observation, on the F20 development path."""
from pathlib import Path
import struct
import subprocess
import tempfile

from f02_trace import ENTRY, NATIVE, PAD, SITES, branch
from f03_trace import SELECTOR_SITES, trace as selector
from strict_fileset import require


def trace(kernel, native, zig):
    # Preserve the F20 selector, scheduling and later diagnostic sites.
    out = bytearray(selector(kernel, native, zig, dt=True, dt_tag="F20"))
    at = PAD + 0xa00
    start = NATIVE + at - ENTRY
    require(not any(out[at:at+256]) and not any(native[start:start+256]), "occupied F21 slot")
    markers = out[PAD:at]
    for old, new, count in ((b"K70U-F20:", b"K70U-F21:", len(SELECTOR_SITES)),
                            (b"K70U20P:", b"K70U21P:", 1), (b"F20:S00:", b"F21:S00:", 1)):
        require(markers.count(old) == count, "unexpected F20 trace labels")
        markers = markers.replace(old, new)
    out[PAD:at] = markers
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp)/"clocks.o", Path(tmp)/"clocks.bin"
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c",
                        Path(__file__).with_suffix(".S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    site, old = SITES[0]
    require(len(code) == 256 and struct.unpack_from("<I", code, 252)[0] == 0x14000000 and
            struct.unpack_from("<I", out, site)[0] == old == 0xd2800000, "F21 branch layout")
    out[at:at+256] = code
    struct.pack_into("<I", out, site, branch(site, at))
    struct.pack_into("<I", out, at+252, branch(at+252, site+4))
    return bytes(out)
