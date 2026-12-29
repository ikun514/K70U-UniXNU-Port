#!/usr/bin/env python3
"""Check the 24B156 per-core handoff in compiled Darwin objects."""
import argparse
from pathlib import Path
import re
import subprocess


def disassemble(path):
    return subprocess.check_output(["llvm-objdump", "-dr", path], text=True).lower()


def require_ordered(text, *patterns):
    for pattern in patterns:
        match = re.search(pattern, text)
        if not match:
            raise SystemExit(f"Missing or out of order in compiled code: {pattern}")
        text = text[match.end():]


def function(text, name):
    match = re.search(r"(?m)^[0-9a-f]+ <[^>]*" + name + r"[^>]*>:\s*", text)
    if not match:
        raise SystemExit(f"Missing function: {name}")
    return re.split(r"(?m)^[0-9a-f]+ <[^>]+>:", text[match.end():], maxsplit=1)[0]


def check(tree):
    cpu = disassemble(tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/cpu.o")
    arm = disassemble(tree / "build/armcpu/ArmCpu.o")
    require_ordered(function(cpu, "_cpu_start"), r"\bctr_el0",
                    "_rothkosecondaryhandoff", r"add\s+x\d+, x\d+, x\d+, lsl #7",
                    "_cpu_ttep", r"dc\s+cvac,",
                    "_bootstrap_pagetables", r"#0x22,\s*lsl\s*#12", r"dc\s+cvac,",
                    r"str\s+wzr, \[x\d+\]", "#0x80", r"dc\s+civac,",
                    r"dsb\s+sy\b", r"\bisb\b", "_pe_cpu_start_internal")
    start = disassemble(tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/start.o")
    slot = (r"mrs\s+x10, mpidr_el1\s*\n.*ubfx\s+x10, x10, #(?:0x)?8, #(?:0x)?3\s*\n"
            r".*add\s+x9, x9, x10, lsl #(?:0x)?7")
    if len(re.findall(slot, start)) != 10:
        raise SystemExit("Expected all ten reset markers to use 128-byte Aff1 slots")
    for name in ("signalcpu", "_armcpu_ipi_selftest"):
        require_ordered(function(arm, name), r"dsb\s+ishst", r"msr\s+icc_sgi1r_el1,", r"\bisb\b")
    # The diagnostic self-probe also reads CNTVCT. Check the driver's polling code separately.
    require_ordered(arm.split("<_armcpu_sgi_selfprobe>:")[0], r"\bisb\b", r"mrs\s+x\d+, cntvct_el0")
    print("PASS 24B156 CPU objects: PoC, 34 bootstrap pages, handoff, SGI and virtual counter")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="resolved DEVELOPMENT trace tree")
    check(parser.parse_args().tree)
