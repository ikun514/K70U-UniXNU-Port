"""K70U 24B156 device-tree iterator binding. No neighbor/order inference."""
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from kc_image import Image

ORIG = 0xfffffe000b442cd8
GOT = 0xfffffe0007f90990
GLOBALS = (0xfffffe0007f08238, 0xfffffe0007f08220)
NAME = "_SecureDTInitEntryIterator"


def check(ok):
    if not ok:
        raise ValueError("24B156 entry iterator ABI mismatch")


def named(image, name):
    hits = [addr for addr, names in image.symbols().items() if name in names]
    check(len(hits) == 1)
    return hits[0]


def body(image, pc, globals_, stock=False):
    # pexpert/gen/device_tree.c and pexpert/pexpert/device_tree.h:
    # two scope pointers followed by three zeroed 64-bit fields.
    starts = set(image.function_starts())
    check(pc in starts)
    end = min(a for a in starts if a > pc)
    check(end - pc in (56, 60))
    ins = list(Cs(CS_ARCH_ARM64, CS_MODE_ARM).disasm(image.read(pc, end - pc), pc))
    if stock:
        check(ins[0].mnemonic == "bti" and ins[0].op_str == "c")
        ins = ins[1:]
    check(len(ins) == 14)
    for i, reg, addr in ((0, "w8", globals_[0]), (3, "x8", globals_[1])):
        check(ins[i].mnemonic == "adrp" and ins[i].op_str == f"x8, #{addr & ~4095:#x}")
        check(ins[i+1].mnemonic == "ldr" and ins[i+1].op_str == f"{reg}, [x8, #{addr & 4095:#x}]")
    check(ins[2].mnemonic == "cbz" and ins[2].op_str == f"w8, #{ins[12].address:#x}")
    zero = ["stp xzr, xzr, [x1, #0x10]", "str xzr, [x1, #0x20]"] if stock else [
        "stp xzr, xzr, [x1, #0x18]", "str xzr, [x1, #0x10]"]
    check([(i.mnemonic + " " + i.op_str).strip() for i in ins[5:]] == [
        "cmp x0, #0", "csel x8, x8, x0, eq", "stp x8, x8, [x1]", *zero,
        "mov w0, #1", "ret", "mov w0, #-1", "ret"])


def bind(pairing, original, native, reference):
    cache = Image(original)
    stock = Image(original, cache.entries["com.apple.kernel"][1])
    fixups = cache.fixups()
    check(fixups[GOT][0] == ORIG)
    # Match the original page-shift target before using the native 16 KiB site.
    if fixups[0xfffffe0008143ee0][0] != 0xfffffe0007e00d40:
        raise ValueError("24B156 page shift target mismatch")
    named(Image(native), "_PAGE_SHIFT_CONST")
    body(stock, ORIG, GLOBALS, stock=True)
    for raw in (reference, native):
        image = Image(raw)
        addr = named(image, NAME)
        variables = (named(image, "_DTInitialized"), named(image, "_DTRootNode"))
        body(image, addr, variables)
    for key, target in zip(GLOBALS, variables):
        check(int(pairing["data"][hex(key)]["native"], 16) == target)
    pairs = pairing["functions"]
    if hex(ORIG) in pairs:
        check(int(pairs[hex(ORIG)]["native"], 16) == addr)
        return
    check(all(int(p["native"], 16) != addr for p in pairs.values()))
    pairs[hex(ORIG)] = dict(native=hex(addr), name=NAME, addend=0, how="reviewed-iterator")
    stats = pairing["stats"]
    stats["functions_matched"] += 1
    stats["functions_by_method"]["reviewed-iterator"] = 1
    stats["kext_targets_named"] += 1
    print("24B156 watchdog device-tree iterator verified against both symbol-bearing builds")
