"""Read-only replay of the F46s high-window handoff on a local ADT."""
import argparse
from pathlib import Path
import runpy
import struct

from fileset_volume import ROOT, lab_dram_12g, require


def check(adt):
    read = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    corrected = lab_dram_12g(adt)
    expected = read(adt)
    chosen = expected["/device-tree/chosen"]
    chosen["dram-size"] = struct.pack("<Q", 0x300000000)
    require(len(adt) == len(corrected) and expected == read(corrected), "unexpected handoff change")
    # F46q and F46s EFISPAN, including the EFIHOLE still excluded by DarwinBoot.
    start, end = 0x16d004000, 0x20d004000
    base = int.from_bytes(chosen["dram-base"], "little")
    size = int.from_bytes(chosen["dram-size"], "little")
    require(base <= start < end <= base + size, "uncovered EFISPAN")
    require(end - start == int.from_bytes(chosen["darwinboot-memory-size"], "little"),
            "wrong owned window size")
    for key in ("dram-base", "darwinboot-memory-floor", "darwinboot-memory-size",
                "darwinboot-memory-excluded"):
        value = chosen[key]
        old = struct.pack("<32sI", key.encode(), len(value)) + value
        require(adt.count(old) == 1, "unexpected field count")
        invalid = adt.replace(old, old[:-1] + bytes([old[-1] ^ 1]))
        try:
            lab_dram_12g(invalid)
        except ValueError:
            continue
        raise ValueError(f"accepted unexpected {key}")
    try:
        lab_dram_12g(corrected)
    except ValueError:
        print(f"PASS {len(adt)} bytes, only dram-size changed. Five invalid handoffs rejected.")
        return
    raise ValueError("accepted second rewrite")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("adt", type=Path, help="original F46s kernel.macho.adt")
    check(parser.parse_args().adt.read_bytes())
