#!/usr/bin/env python3
"""Assemble an offline K70U v4 transport sample. No device operations."""
import argparse
from pathlib import Path
import struct

import lz4.block

PAGE = 4096
MIB = 1 << 20
ROOT = Path(__file__).resolve().parents[1]
MAGIC = b"\x02\x21\x4c\x18"


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def page(n):
    return (n + PAGE - 1) // PAGE * PAGE


def reference(images):
    with (images / "boot.img").open("rb") as f:
        h = f.read(PAGE)
        require(h[:8] == b"ANDROID!" and struct.unpack_from("<I", h, 40)[0] == 4
                and struct.unpack_from("<I", h, 20)[0] == 1584, "expected boot v4")
        require(f.read(4) == MAGIC, "expected legacy LZ4")
        length, = struct.unpack("<I", f.read(4))
        require(0 < length < 9 * MIB, "invalid LZ4 block size")
        first = lz4.block.decompress(f.read(length), uncompressed_size=8 * MIB)
        require(first[56:60] == b"ARMd" and struct.unpack_from("<Q", first, 8)[0] == 0
                and struct.unpack_from("<Q", first, 24)[0] == 10, "unexpected Image layout")
    with (images / "vendor_boot.img").open("rb") as f:
        vendor = f.read(PAGE)
        require(vendor[:8] == b"VNDRBOOT" and struct.unpack_from("<4I", vendor, 8)
                == (4, PAGE, 0x40000000, 0x66f00000)
                and struct.unpack_from("<Q", vendor, 2104)[0] == 0x47c80000, "vendor layout")
    with (images / "init_boot.img").open("rb") as f:
        init = f.read(PAGE)
        require(init[:8] == b"ANDROID!" and struct.unpack_from("<I", init, 40)[0] == 4,
                "init_boot layout")
    v, = struct.unpack_from("<I", vendor, 24)
    i, = struct.unpack_from("<I", init, 12)
    require(0 < v < 64 * MIB and 0 < i < 8 * MIB, "invalid ramdisk sizes")
    return page(v) + page(i)


def firmware_block(shim, fd):
    require(len(shim) == PAGE and shim[56:60] == b"ARMd" and
            struct.unpack_from("<3Q", shim, 8) == (0, PAGE + 2*MIB, 10), "K70U shim required")
    require(len(fd) == 2*MIB and struct.unpack_from("<Q4s", fd, 32) == (len(fd), b"_FVH"),
            "unexpected firmware volume")
    block = lz4.block.compress(shim + fd, store_size=False)
    return MAGIC + struct.pack("<I", len(block)) + block


def builtin_menu(images, shim, fd):
    # Separate init_boot remains intact. UniXNU falls back to its built-in
    # menu without a FAT volume. No Android kernel or diagnostic return path.
    kernel = firmware_block(shim, fd)
    with (images / "boot.img").open("rb") as f:
        header = bytearray(f.read(PAGE))
    require(not any(header[44:]) and not any(header[12:16]), "expected an empty v4 command line and ramdisk")
    struct.pack_into("<I", header, 8, len(kernel))
    tag = b"k70u.uefi=68e275f:menu"
    header[44:44+len(tag)] = tag
    return bytes(header) + kernel.ljust(page(len(kernel)), b"\0")


def pack(shim, fd, fat, overhead):
    require(len(fat) == 40*MIB and fat[71:90] == b"K70UTEST   FAT32   "
            and fat[510:512] == b"\x55\xaa" and struct.unpack_from("<I", fat, 32)[0] == 81920,
            "expected offline 40 MiB FAT32 fixture")
    require(overhead + page(len(fat)) < 113*MIB, "initrd envelope exceeded")
    kernel = firmware_block(shim, fd)
    header = struct.pack("<8s4I4II1536sI", b"ANDROID!", len(kernel), len(fat), 0, 1584,
                         0, 0, 0, 0, 4, b"", 0)
    data = header.ljust(PAGE, b"\0") + kernel.ljust(page(len(kernel)), b"\0") + fat
    require(len(data) <= 64*MIB, "boot transport overflow")
    return data


def unpack(data):
    k, r = struct.unpack_from("<II", data, 8)
    require(data[:8] == b"ANDROID!" and struct.unpack_from("<I", data, 40)[0] == 4
            and len(data) == PAGE + page(k) + r, "v4 layout")
    kernel = data[PAGE:PAGE + k]
    require(kernel[:4] == MAGIC and struct.unpack_from("<I", kernel, 4)[0] == k - 8,
            "bad LZ4 block")
    return lz4.block.decompress(kernel[8:], uncompressed_size=8*MIB), data[PAGE + page(k):]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builtin-menu", action="store_true")
    for name in ("images", "shim", "fd"):
        parser.add_argument(name, type=Path)
    parser.add_argument("fat", type=Path, nargs="?")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.builtin_menu:
        if args.fat or args.fd.name != "SILICIUM_UEFI-68e275f-release.fd":
            parser.error("built-in menu requires the 68e275f RELEASE FD and no FAT")
        if args.output.resolve().is_relative_to(ROOT) or not args.output.name.endswith(".offline.bin"):
            parser.error("use a new *.offline.bin outside the repository")
        reference(args.images)
        shim, fd = args.shim.read_bytes(), args.fd.read_bytes()
        data = builtin_menu(args.images, shim, fd)
        require(unpack(data) == (shim + fd, b""), "menu transport mismatch")
        with args.output.open("xb") as f:
            f.write(data)
        print(f"Built-in menu, v4 body {len(data)}, kernel {struct.unpack_from('<I', data, 8)[0]}")
        raise SystemExit(0)
    if not args.fat:
        parser.error("provide a test volume or --builtin-menu")
    if args.output.resolve().is_relative_to(ROOT) or not args.output.name.endswith(".offline-v4.bin"):
        parser.error("Use a new *.offline-v4.bin file outside the repository")
    overhead = reference(args.images)
    shim, fd, fat = (p.read_bytes() for p in (args.shim, args.fd, args.fat))
    data = pack(shim, fd, fat, overhead)
    raw, volume = unpack(data)
    require(raw == shim + fd and volume == fat, "transport round trip failed")
    with args.output.open("xb") as f:
        f.write(data)
    print(f"v4 bytes={len(data)}, LZ4 bytes={struct.unpack_from('<I', data, 8)[0]}, "
          f"FAT offset={len(data)-len(fat)}, page-rounded initrd={overhead + len(fat)}")
    print("OFFLINE ONLY. No flash or phone execution.")
