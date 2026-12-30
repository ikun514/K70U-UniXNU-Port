"""Stage a read-only UFS build outside the checkout without rewriting driver sources."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[2]
DRIVER = ROOT / "drivers/RothkoRamMedia"
MODES = {"sync": "F39", "sample": "F40", "wake": "F41", "audit": "F42", "trust": "F44"}


def ram_var(media, mib=128):
    """Store only nonzero pages of the fresh volatile volume in the build."""
    size = mib << 20
    blocks = size // 4096
    container = "7ad6bd15-57cf-4a67-8800-8386fe888123"
    volume = "11d026ae-d2ce-41fb-bdc3-61ad7a156e55"
    with tempfile.TemporaryDirectory(dir=media) as tmp:
        path = Path(tmp) / "empty.apfs"
        with path.open("xb") as f:
            f.truncate(size)
        subprocess.run(["mkapfs", "-s", "-L", "Data", "-U", container, "-u", volume, path], check=True)
        subprocess.run(["apfsck", path], check=True)
        disk = path.read_bytes()
    if (len(disk) != size or struct.unpack_from("<4sIQ", disk, 32) != (b"NXSB", 4096, blocks)
            or disk[72:88] != uuid.UUID(container).bytes or uuid.UUID(volume).bytes not in disk):
        raise ValueError("unexpected blank RAM volume")
    with (media / "UfsConfig.h").open("a", encoding="ascii", newline="\n") as config:
        config.write(f"#define ROTHKO_VAR_BYTES {size}U\n")
        if mib in (512, 1024, 2048):
            config.write("#define ROTHKO_SPARSE_VAR 1\n")
    with (media / "RamVar.h").open("x", encoding="ascii", newline="\n") as out:
        out.write("static const struct { unsigned index; unsigned char data[4096]; } ramPages[] = {\n")
        for i in range(blocks):
            page = disk[i*4096:(i+1)*4096]
            if page != bytes(4096):
                out.write("{%d,{%s}},\n" % (i, ",".join(map(str, page))))
        out.write("};\n")


def profile(anchor, g1, probe_io, matching):
    if (matching and not probe_io) or (probe_io and not g1) or (g1 and not anchor):
        raise ValueError("incomplete UFS profile")
    if matching is not None:
        return MODES[matching]
    return "F38" if probe_io else "F37" if g1 else "F36" if anchor else "F35"


def stage(media, anchor=None, g1=False, probe_io=False, matching=None):
    tag = profile(anchor, g1, probe_io, matching)
    if anchor:
        key = anchor.read_bytes()
        if len(key) != 395 or key[:8] != b"VROOTKEY" or key[-3:] != b"\x01\x00\x01":
            raise ValueError("use a 395-byte independent VerifiedRoot public anchor")

    # F35/F36 used an F30 prefix for hex counters, separate from stage markers.
    counter = "F30" if tag in ("F35", "F36") else tag
    flags = {
        "VERIFIED": bool(anchor),
        "G1": g1,
        "PROBE": probe_io,
        "MATCH": matching in ("sync", "sample", "wake"),
        "SAMPLE": matching in ("sample", "wake"),
        "WAKE": matching == "wake",
        "TRACE": matching == "trust",
        "PAGED": matching in ("audit", "trust"),
    }
    media.mkdir()
    config = ["#pragma once", f'#define ROTHKO_UFS_PREFIX "K70U-{tag}:"',
              "#define ROTHKO_UFS_HEX_TAG " + ",".join(map(repr, counter))]
    config.extend(f"#define ROTHKO_UFS_{name} {int(value)}" for name, value in flags.items())
    (media / "UfsConfig.h").write_text("\n".join(config) + "\n", encoding="ascii")

    for name in ("build.py", "Runtime.cpp", "RothkoUfsMedia.cpp", "RothkoUfsEngine.cpp",
                 "RothkoUfsEngine.h", "LabLog.h", "LabLog.cpp"):
        shutil.copyfile(DRIVER / "Ufs" / name, media / name)
    shutil.copyfile(DRIVER / "BootTrace.cpp", media / "BootTrace.cpp")
    if anchor:
        data = ",".join(map(str, key))
        (media / "UfsAnchor.h").write_text(
            f"static const uint8_t rothkoAnchor[] = {{{data}}};\n", encoding="ascii")
        for name in ("VerifiedPair.h", "PolicyWindow.h", "LinkG1.h", "G1Host.h",
                     "MediaProbe.h", "MatchWindow.h", "AuditOnly.h", "MediaAudit.h"):
            shutil.copyfile(DRIVER / name, media / name)
        for name in ("include/verified_root.h", "src/verified_root.c", "adapters/xnu_crypto.c"):
            shutil.copyfile(ROOT / "kits/VerifiedRoot" / name, media / Path(name).name)
    return media / "build.py"
