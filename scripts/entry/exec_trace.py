#!/usr/bin/env python3
"""Resolve K70U exec markers using the actual fileset, native kernel and 24B156 OS."""
import argparse
from pathlib import Path
import plistlib
import re
import struct
import subprocess
import sys
import tomllib
import types
import uuid

ROOT = Path(__file__).resolve().parents[2]


class Raw:
    """Single-reader file adapter for Windows hosts without os.pread."""
    def __init__(self, path):
        self.size = path.stat().st_size
        self.f = path.open("rb")

    def read(self, off, length):
        if off < 0 or length < 0 or off + length > self.size:
            raise ValueError("APFS read outside OS")
        self.f.seek(off)
        data = self.f.read(length)
        if len(data) != length:
            raise IOError("short APFS read")
        return data

    def close(self):
        self.f.close()


def os_dyld(diting, path):
    rev = tomllib.loads((ROOT / "iphone-reference.toml").read_text("utf8"))["iphone_reference"]["revision"]

    def ref(name):
        return subprocess.check_output(["git", "-C", diting, "show", f"{rev}:{name}"])

    images = tomllib.loads(ref("migration/ios27/target.toml").decode())["images"]
    if path.stat().st_size != images["os_bytes"]:
        raise ValueError("expected raw OS, not a restore disk")
    apfs = types.ModuleType("apfs")
    exec(compile(ref("tools/apfs/apfs.py"), "apfs.py", "exec"), apfs.__dict__)
    apfs.open_image = Raw
    c = apfs.Container(path)
    try:
        volume, = (v for v in c.volumes() if uuid.UUID(bytes=v.vol_uuid) == uuid.UUID(images["os_volume_uuid"]))

        def read(name):
            oid, kind = volume.lookup(name)
            node = volume.inode(oid)
            if kind != 8 or not node.is_reg or not 0 < node.size <= 16 << 20:
                raise ValueError(f"unexpected {name}")
            return node.contents()

        info = plistlib.loads(read("/System/Library/CoreServices/SystemVersion.plist"))
        if (info["ProductName"], info["ProductVersion"], info["ProductBuildVersion"]) != (
                "iPhone OS", "27.2.1", "24B156") or info.get("ReleaseType") == "Restore":
            raise ValueError("OS version mismatch")
        return read("/usr/lib/dyld")
    finally:
        c.close()


def describe(symbols, address):
    start = max(s for s in symbols if s <= address)
    return f"{'/'.join(sorted(symbols[start]))}+0x{address - start:x}"


def branch(image, pc):
    word, = struct.unpack("<I", image.read(pc, 4))
    if word >> 26 != 0x25:
        raise ValueError(f"no arm64 BL at {pc:#x}")
    return pc + (((word & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4


def exits(fileset, native, log):
    member = type(fileset)(fileset.data, fileset.entries["com.apple.kernel"][1])

    def segment(image):
        return next(sz for sz in image.segments if sz["name"] == "__TEXT_EXEC")

    # The prelinker moves executable text separately from the header.
    delta = segment(member)["va"] - segment(native)["va"]
    syms = native.symbols()
    for raw in re.findall(rb"\[S\]EXIT_DET: ra=(0x[\da-f]+) pid=1 ", log):
        ra = int(raw, 16)
        call = ra - delta - 4
        dst = branch(native, call)
        if branch(member, ra - 4) != dst + delta or "_proc_prepareexit" not in syms.get(dst, ()):
            raise ValueError("unexpected caller, slide or kernel pair")
        print(f"RA {ra:#x} -> {ra-delta:#x} {describe(syms, ra-delta)} "
              f"via {describe(syms, call)} -> _proc_prepareexit")


def user(dyld, log):
    # F34's initial user PC comes from dyld's LC_UNIXTHREAD (ARM_THREAD_STATE64).
    at, length = dyld.command(5)
    if dyld.kind != 7 or length < 288 or struct.unpack_from("<II", dyld.data, at + 8) != (6, 68):
        raise ValueError("expected 24B156 dyld ARM_THREAD_STATE64")
    entry, = struct.unpack_from("<Q", dyld.data, at + 16 + 32*8)
    syms = dyld.symbols()
    if "__dyld_start" not in syms.get(entry, ()):
        raise ValueError("unexpected dyld entry")
    matches = list(re.finditer(rb"\[S\]EXEC_DONE: pid=1 lret=0 entry=(0x[\da-f]+)", log))
    if len(matches) != 1:
        raise ValueError("expected one PID 1 entry")
    base = int(matches[0][1], 16) - entry
    if base < 0 or base & 4095:
        raise ValueError("unaligned dyld base")
    print(f"dyld base {base:#x} entry {describe(syms, entry)}")
    for values in re.findall(rb"\[S\]UABORT: pc=(0x[\da-f]+) esr=(0x[\da-f]+) far=(0x[\da-f]+)",
                             log[matches[0].end():]):
        pc, esr, far = (int(s, 16) for s in values)
        rel = pc - base
        section = dyld.section(rel)
        label = "outside dyld code"
        if section and section["name"] == "__text":
            label = describe(syms, rel)
        print(f"PC {pc:#x} ESR {esr:#x} FAR {far:#x} {label}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("core", "diting", "native", "fileset", "os", "pmsg"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.core / "kits" / "XnuPrelink"))
    from kc_image import Image
    data = args.pmsg.read_bytes()
    exits(Image(args.fileset.read_bytes()), Image(args.native.read_bytes()), data)
    user(Image(os_dyld(args.diting, args.os)), data)
