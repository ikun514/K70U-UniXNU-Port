"""Reviewed K70U 24B156 bindings. No neighbor/order inference."""
from bisect import bisect_right
from hashlib import sha256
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


# The same stock identities were resolved in five independent K70U maps.
# Each tuple pins a stock function start, one input fixup, the full original
# function digest and a symbol required in both new 16 KiB executables.
REVIEWED = (
    (0xfffffe000ad1f5a4, 0xfffffe000844eb60, "f67f54eb6696ce1d304c73aac1be6de4e324cb9200a0a7f92df49eed38b146f8",
     "_mach_vm_pressure_level_monitor"),
    (0xfffffe000ae08cf4, 0xfffffe000844f000, "4f4d7c221d03259f5a5431d8efdac98d966ea182bd2d7a7edb345a7ef4f7244f",
     "_vfs_getnewfsid"),
    (0xfffffe000ae0cd68, 0xfffffe000844f210, "8d3d1853b20cee30ab897644b030b9a469a3d59a987ccda051a1650e6e6cf654",
     "_vnode_isinuse"),
    (0xfffffe000b0fd72c, 0xfffffe000844ea18, "0f34b3d86b2732805bb8d5bd293d17043bb8bf266def106cf89e335140903608",
     "_ktriage_register_subsystem_strings"),
    (0xfffffe000b18dbdc, 0xfffffe000812e2e0, "5793a673a4b25c31b822f2c16ee5a3f1702aa4eeb207583e3c5044d34465623d",
     "_kern_stack_snapshot_with_reason"),
    (0xfffffe000b2ba1dc, 0xfffffe000844e4b8, "ded3da72806ca656100cf42b59f903e8e621fe0575f52008fba6415eb21cf918",
     "_bdevsw_remove"),
    (0xfffffe000b3e14d4, 0xfffffe0008149038, "c3c4ad5122b204aaa1fe504cc68ac624776affe34c099a8d59b653735272ebdd",
     "__ZN10IOReporter15configureReportEP19IOReportChannelListjPvS2_"),
)


def reviewed_functions(pairing, stock, fixups, reference, native):
    starts = sorted(stock.function_starts())
    functions = pairing["functions"]
    pending = {}
    for addr, site, digest, name in REVIEWED:
        pos = bisect_right(starts, addr)
        if not (0 < pos < len(starts) and starts[pos-1] == addr and
                fixups[site][0] == addr and sha256(stock.read(addr, starts[pos]-addr)).hexdigest() == digest):
            raise ValueError(f"unexpected 24B156 stock reference for {name}")
        for image in (reference, native):
            target = named(image, name)
            if target not in image.function_starts():
                raise ValueError(f"not a function entry: {name}")
        key = hex(addr)
        if key in functions:
            if int(functions[key]["native"], 16) != target or functions[key].get("addend", 0):
                raise ValueError(f"conflicting match for {name}")
            continue
        if any(int(v["native"], 16) == target for v in (*functions.values(), *pending.values())):
            raise ValueError(f"already bound target for {name}")
        pending[key] = dict(native=hex(target), name=name, addend=0, how="reviewed-24B156")
    if pending:
        functions.update(pending)
        stats = pairing["stats"]
        stats["functions_matched"] += len(pending)
        methods = stats["functions_by_method"]
        methods["reviewed-24B156"] = methods.get("reviewed-24B156", 0) + len(pending)
        stats["kext_targets_named"] += len(pending)
    print(f"24B156 verified {len(REVIEWED)} stock targets, added {len(pending)} bindings")


def bind(pairing, original, native, reference):
    cache = Image(original)
    stock = Image(original, cache.entries["com.apple.kernel"][1])
    fixups = cache.fixups()
    check(fixups[GOT][0] == ORIG)
    # Match the original page-shift target before using the native 16 KiB site.
    if fixups[0xfffffe0008143ee0][0] != 0xfffffe0007e00d40:
        raise ValueError("24B156 page shift target mismatch")
    dev = Image(native)
    named(dev, "_PAGE_SHIFT_CONST")
    reviewed_functions(pairing, stock, fixups, Image(reference), dev)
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
