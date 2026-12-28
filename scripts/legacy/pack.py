#!/usr/bin/env python3
"""Offline reproduction only. The 842a7f6 image timed out on hardware. Do not flash."""
import argparse
from pathlib import Path
import re
import struct
import sys

import lz4.block
from thread_starts import STARTS, adapt

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "entry"))
from boot_layout import inspect

BASE, STUB, XNU = 0x40000000, 0x42400000, 0x42404000
VM = 0xfffffff007004000
PC, START, EXIT = 0x54a490, 0x54c05c, 0x54c08c
LINUX_PC = 0x41bfa460
BLOCK = 8 << 20
MAGIC = b"\x02\x21\x4c\x18"
BANNER = 0x12dee81
BANNER_TEMPLATE = b"K70U-XNU 000000:0:pending!  "
TABLE_EXIT = 0x54c294
TRANSLATE_EXIT = 0x54c348
ARM_INIT = 0xc1f608
FRAME_EXIT = ARM_INIT + 19*4
SYNC_EXIT = 0x5460e8
PLATFORM_EXIT = 0xc1fc90
CLOCK_EXIT = 0xc1fe04
TABLE_ROOT = 0x425b7000
TABLE_WINDOW = 12 << 21


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def decode(src):
    require(src.startswith(MAGIC), "legacy LZ4 required")
    data = bytearray()
    off = 4
    while off < len(src):
        n, = struct.unpack_from("<I", src, off)
        off += 4
        require(0 < n <= len(src)-off, "block size")
        data.extend(lz4.block.decompress(src[off:off+n], uncompressed_size=BLOCK))
        off += n
        require(len(data) <= 64 << 20, "kernel extent")
    return data


def branch(src, dst):
    diff = dst - src
    require(diff % 4 == 0 and -(1 << 27) <= diff < (1 << 27), "branch range")
    return struct.pack("<I", 0x14000000 | (diff >> 2 & 0x3ffffff))


def native_returns(image):
    require(struct.unpack_from("<3I", image, 0x54c418) ==
            (0xd5181000, 0xd5033fdf, 0xf2e00001) and
            struct.unpack_from("<3I", image, 0x54c448) ==
            (0x8b160280, 0xcb170000, 0xd65f03c0), "native SCTLR or return")
    require(struct.unpack_from("<20I", image, ARM_INIT) == (
        0xd503237f, 0xd10343ff, 0xa9076ffc, 0xa90867fa, 0xa9095ff8,
        0xa90a57f6, 0xa90b4ff4, 0xa90c7bfd, 0x910303fd, 0xaa0003f3,
        0xd00008c8, 0x910ac108, 0xf9400108, 0xf81a83a8, 0xa903ffff,
        0xb90037ff, 0xb0ff9f16, 0x910002d6, 0xb9401ac8, 0x37f808a8), "arm_init frame")
    require(image[0x545000:0x545004] == branch(0x545000, 0x546000)
            and struct.unpack_from("<3I", image, 0x546000) ==
            (0xa9bf07e0, 0xd5385201, 0x36f806e1)
            and struct.unpack_from("<2I", image, SYNC_EXIT-4) == (0xa8c107e0, 0xd50040bf),
            "EL1t synchronous vector")
    for src, dst in ((FRAME_EXIT, 0x680), (SYNC_EXIT, 0x800)):
        image[src:src+4] = branch(XNU+src, STUB+dst)


def stage(kernel, tables=False, translate=False, native=False, platform=False, clock=False):
    magic, cpu, sub, kind, n, length = struct.unpack_from("<6I", kernel)
    require((magic, cpu, sub & 255, kind) == (0xfeedfacf, 0x100000c, 2, 2), "arm64e executable")
    image = bytearray()
    off = 32
    entries = []
    segments = 0
    symbols = []
    for _ in range(n):
        cmd, size = struct.unpack_from("<II", kernel, off)
        require(8 <= size <= len(kernel)-off, "load command bounds")
        if cmd == 0x19:
            va, mem, start, count = struct.unpack_from("<4Q", kernel, off+24)
            if mem:
                require(va == VM+len(image) and count <= mem and start+count <= len(kernel)
                        and va+mem <= VM+0x1800000, "unexpected segment")
                image.extend(kernel[start:start+count])
                image.extend(bytes(mem-count))
                segments += 1
        if native and cmd == 2:
            sym, count, strings, length_str = struct.unpack_from("<4I", kernel, off+8)
            require(sym+16*count <= len(kernel) and strings+length_str <= len(kernel),
                    "symbol table bounds")
            for pos in range(sym, sym+16*count, 16):
                name, kind, _, _, addr = struct.unpack_from("<IBBHQ", kernel, pos)
                if (kind & 0xe) == 0xe and name+10 <= length_str and kernel.startswith(
                        b"_arm_init\0", strings+name):
                    symbols.append(addr)
        if cmd == 5:
            require(struct.unpack_from("<II", kernel, off+8) == (6, 68), "thread state")
            entries.append(struct.unpack_from("<Q", kernel, off+272)[0])
        off += size
    require(off == length+32 and segments == 10 and entries == [VM+PC], "native entry")
    require(image[PC:PC+4] == branch(PC, START), "entry branch changed")
    # Match the native c94ea72 instructions through the first boot_args loads.
    require(struct.unpack_from("<13I", image, START) == (
        0xd510109f, 0xd5034fdf, 0xaa0003f4, 0xd2800015, 0xf0ffffe0, 0x91000000,
        0xd518c000, 0xf9400696, 0xf9400a97, 0xf9400e98, 0xf0ffe339, 0xf9423a9a,
        0xd51bd07f), "startup sequence changed")
    stop = TABLE_EXIT if tables else EXIT
    if tables:
        require(struct.unpack_from("<II", image, stop-4) == (0xd5033b9f, 0x14000001)
                and len(image) == 0x17b8000 and VM % (2 << 20) == XNU % (2 << 20)
                and not any(image[TABLE_ROOT-XNU:TABLE_ROOT-XNU+34*4096]),
                "unexpected page table bootstrap")
    if translate:
        stop = TRANSLATE_EXIT
        require(tables and struct.unpack_from("<I", image, stop)[0] == 0xd518c000
                and struct.unpack_from("<4I", image, 0x551c80) == (
                    0xd5033b9f, 0xd5182000, 0xd5033fdf, 0xd65f03c0), "unexpected TTBR path")
    if native:
        require(translate and symbols == [VM+ARM_INIT], "expected _arm_init symbol")
        if platform:
            require(struct.unpack_from("<4I", image, PLATFORM_EXIT-12) ==
                    (0x52800000, 0xaa1403e1, 0x97fe4a4e, 0x97e4cc05), "PE_init_platform call")
            stop = CLOCK_EXIT if clock else PLATFORM_EXIT
            if clock:
                require(struct.unpack_from("<4I", image, stop-12) ==
                        (0xb902429f, 0x97e4704a, 0x97e4dc4c, 0xf0ffa3c0), "clock path")
            image[stop:stop+4] = branch(XNU+stop, STUB+0x680)
        else:
            native_returns(image)
    else:
        image[stop:stop+4] = branch(XNU+stop, STUB+0x200)
    return image


def boot_picture(header):
    match = re.search(rb"gAppleBootPict\[\]\s*=\s*\{([^}]*)\}", header)
    require(match, "missing gAppleBootPict in local XNU AppleBoot.h")
    samples = [int(v, 16) for v in re.findall(rb"0x([0-9a-fA-F]{2})", match[1])]
    require(len(samples) == 128*128 and min(samples) == 1 and samples.count(80) == 5309
            and samples.count(1) == 10623, "unknown boot picture")
    return bytes(min(255, ((v-1)*255+39)//79) for v in samples)


def pack(boot, shim, kernel, adt, tag, logo=None, picture=None):
    require(re.fullmatch("[0-9a-f]{6}", tag), "six hex digits required")
    inspect(boot)
    require(len(boot) == 64 << 20 and boot[:8] == b"ANDROID!" and
            struct.unpack_from("<4I", boot, 8) == (16645057, 0, 0, 1584) and
            struct.unpack_from("<I", boot, 40)[0] == 4 and not any(boot[44:4096]),
            "unexpected Android v4 reference")
    raw = decode(boot[4096:4096+16645057])
    require(len(raw) == 0x220da00 and raw[56:60] == b"ARMd" and
            b"Linux version 6.1.162-android14-11-gddab21e1a7ae " in raw and
            struct.unpack_from("<3Q", raw, 8) == (0, 0x22b0000, 10) and
            raw[4:8] == branch(BASE+4, LINUX_PC), "unexpected Linux Image")
    banner = shim[0x300:0x31c] == BANNER_TEMPLATE
    tables = shim[0x328:0x32c] == b"PT12"
    translate = shim[0x32c:0x330] == b"MMU1"
    require(not tables or banner, "tables require the Linux banner")
    require(len(shim) == 4096 and shim[4:8] == struct.pack("<I", 0x10fffff3)
            and (banner or shim[0x300:0x318] == b"k70u.xnu=000000:pending!")
            and shim[0x320:0x328] == bytes(8), "wrong return shim")
    require(0 < len(adt) <= 0x4000 and b"iPhone18,2" in adt, "expected lab ADT")
    token = f"k70u.xnu={tag}:pending!".encode()
    raw[4:8] = branch(BASE+4, STUB)
    raw.extend(bytes(STUB-BASE-len(raw)))
    code = bytearray(shim)
    if banner:
        require(raw[BANNER:BANNER+30] == b"Sat Dec 26 09:06:57 UTC 2026\n\0"
                and raw[BANNER-297:BANNER-283] == b"Linux version ", "unexpected banner")
        label = BANNER_TEMPLATE.replace(b"000000", tag.encode())
        code[0x300:0x31c] = label
        raw[BANNER:BANNER+28] = label
    else:
        code[0x300:0x318] = token
    code[0x320:0x324] = branch(STUB+0x320, XNU+PC)
    code[0x324:0x328] = branch(STUB+0x324, LINUX_PC)
    raw.extend(code)
    display = shim[0x330:0x334] == b"LOG1"
    require(display == (logo is not None) == (picture is not None), "logo arguments")
    clock = shim[0x330:0x334] == b"CLK1"
    platform = clock or display or shim[0x330:0x334] == b"PE01"
    image = stage(kernel, tables, translate, platform or shim[0x330:0x334] == b"NAT1", platform, clock)
    used = len(image) + 0x4000
    span = TABLE_WINDOW if tables else used
    args = bytearray(XNU-STUB-4096)
    struct.pack_into("<HH4x4Q", args, 0, 2, 2, VM, XNU, span, XNU+used)
    struct.pack_into("<QI", args, 96, VM+len(image), len(adt))
    if display:
        struct.pack_into("<6Q", args, 40, 0xfd91f000, 1, 4992, 1220, 2712, 32)
    struct.pack_into("<QQ", args, 0x470, 0, span)
    if platform:
        starts = adapt(kernel, image, VM, STUB+STARTS-XNU)
        args[STARTS-4096:STARTS-4096+len(starts)] = starts
    raw.extend(args)
    require(BASE+len(raw) == XNU, "placement")
    raw.extend(image)
    raw.extend(adt.ljust(0x4000, b"\0"))
    raw.extend(bytes(span-used))
    if display:
        require(XNU+used <= 0x43bd0000 and 0 < len(logo) < 65536
                and len(picture) == 16384 and BASE+len(raw) >= 0x43be4000, "display layout")
        raw[0x3bd0000:0x3bd0000+len(logo)] = logo
        raw[0x3be0000:0x3be4000] = picture
    require(len(raw) < 64 << 20 and BASE+len(raw) < 0x47c80000, "image overflow")
    struct.pack_into("<Q", raw, 16, len(raw))
    compressed = bytearray(MAGIC)
    for off in range(0, len(raw), BLOCK):
        chunk = lz4.block.compress(bytes(raw[off:off+BLOCK]), store_size=False)
        compressed.extend(struct.pack("<I", len(chunk)))
        compressed.extend(chunk)
    header = bytearray(boot[:4096])
    struct.pack_into("<I", header, 8, len(compressed))
    header[44:44+len(token)] = token
    result = header + compressed + bytes(-len(compressed) % 4096)
    require(len(result) < len(boot), "transport overflow")
    print(f"Image {len(raw):#x}, boot {len(result)}, entry {XNU+PC:#x}, return {LINUX_PC:#x}")
    print("Offline payload only. Missing release GKI certificates and boot AVB footer. Do not flash.")
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for key in ["boot", "shim", "kernel", "adt", "out"]:
        p.add_argument(key, type=Path)
    p.add_argument("--tag", required=True)
    p.add_argument("--logo", type=Path, help="flat boot_logo helper")
    p.add_argument("--apple-boot", type=Path, help="local AppleBoot.h from XNU 12377.121.6")
    a = p.parse_args()
    require(not a.out.resolve().is_relative_to(Path(__file__).resolve().parents[2]),
            "keep all artifacts outside the source tree")
    require(a.out.name.endswith(".offline.bin"), "withdrawn hardware test, use *.offline.bin")
    data = pack(*(path.read_bytes() for path in (a.boot, a.shim, a.kernel, a.adt)), a.tag,
                a.logo.read_bytes() if a.logo else None,
                boot_picture(a.apple_boot.read_bytes()) if a.apple_boot else None)
    with a.out.open("xb") as stream:
        stream.write(data)
