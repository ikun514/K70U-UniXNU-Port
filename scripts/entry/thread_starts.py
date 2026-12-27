"""Adapt c94ea72's linked chained starts to arm_slide_rebase_and_sign_image.

See osfmk/arm/arm_init.c and osfmk/mach/dyld_kernel_fixups.h in
xnu-12377.121.6. Leave all authenticated entries to native XNU.
"""
import struct

STARTS = 0x2000  # reserved page after boot_args, relative to STUB


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def adapt(kernel, image, vm, starts_offset):
    off = 32
    commands = []
    segments = []
    for _ in range(struct.unpack_from("<I", kernel, 16)[0]):
        cmd, size = struct.unpack_from("<II", kernel, off)
        if cmd == 0x80000034:
            commands.append(struct.unpack_from("<II", kernel, off+8))
        if cmd == 0x19:
            segments.append(struct.unpack_from("<QQ", kernel, off+24))
        off += size
    check(commands == [(0xd9c000, 0x558)], "unexpected chained fixups command")
    pos, size = commands[0]
    blob = kernel[pos:pos+size]
    check(struct.unpack_from("<7I", blob) == (0, 32, 1360, 1360, 0, 1, 0),
          "unexpected imports or starts")
    n, = struct.unpack_from("<I", blob, 32)
    check(n == len(segments) == 18, "segment count")
    starts = []
    prev = -8
    normal = authenticated = 0
    for index, rel in enumerate(struct.unpack_from(f"<{n}I", blob, 36)):
        if not rel:
            continue
        at = 32+rel
        length, page, fmt, base, maximum, count = struct.unpack_from("<IHHQIH", blob, at)
        va, extent = segments[index]
        check((length, page, fmt, base, maximum) == (22+2*count, 4096, 7, va-vm, 0)
              and at+length <= len(blob) and count*page <= extent, "unexpected segment starts")
        for number, first in enumerate(struct.unpack_from(f"<{count}H", blob, at+22)):
            if first == 0xffff:
                continue
            block = base+number*page
            slot = block+first
            starts.append(slot)
            while True:
                # A 4-byte-aligned record may straddle two pages.
                check(prev+8 <= slot < block+page and slot % 4 == 0
                      and slot+8 <= base+extent, "overlapping or invalid chain")
                word, = struct.unpack_from("<Q", image, slot)
                check(not word & (1 << 62), "unexpected bind")
                if word >> 63:
                    check((word & 0xffffffff) < len(image), "invalid authenticated target")
                    authenticated += 1
                else:
                    # Format 7 stores image offsets. The native threaded loader
                    # consumes a split link-time VA and the same 4-byte delta.
                    target = word & ((1 << 51)-1)
                    check(target < len(image), "unexpected tagged or external target")
                    addr = vm+target
                    value = (word >> 51 << 51) | (addr >> 56 << 43) | (addr & ((1 << 43)-1))
                    struct.pack_into("<Q", image, slot, value)
                    normal += 1
                prev = slot
                delta = (word >> 51) & 2047
                if not delta:
                    break
                slot += delta*4
    check((len(starts), normal, authenticated) == (369, 72766, 30562), "different chain layout")
    table = struct.pack(f"<{len(starts)+1}I", 0, *starts)
    check(len(table) <= 4096, "starts overflow")
    # Point arm_init's two ADRP/ADD pairs at the previously empty range.
    pc = 0xc1f658
    check(struct.unpack_from("<4I", image, pc) ==
          (0xf0ffabc8, 0x91251d08, 0xf0ffabc9, 0x91251d29), "different thread starts site")
    for reg, dest in ((8, starts_offset), (9, starts_offset+len(table))):
        pages = (dest >> 12) - (pc >> 12)
        adrp = 0x90000000 | ((pages & 3) << 29) | (((pages >> 2) & 0x7ffff) << 5) | reg
        add = 0x91000000 | ((dest & 4095) << 10) | (reg << 5) | reg
        struct.pack_into("<2I", image, pc, adrp, add)
        pc += 8
    return table
