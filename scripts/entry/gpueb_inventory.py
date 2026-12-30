# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Resolve K70U GPUEB resources from the running Android FDT, without MMIO."""
import argparse
from pathlib import Path
import sys


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def named_rows(node, key, names, width):
    words = node.cells(key)
    labels = node.strings(names)
    require(labels and len(labels) == len(set(labels)) and len(words) == len(labels)*width,
            f"inconsistent {key} / {names}")
    return {label: words[i*width:(i+1)*width] for i, label in enumerate(labels)}


def wide(pair):
    hi, lo = pair
    return hi << 32 | lo


def inventory(tree):
    mali, = (n for n in tree.walk() if n.name.startswith("mali@"))
    freq, = (n for n in tree.walk() if n.name.startswith("gpufreq@"))
    smmu = named_rows(freq, "reg", "reg-names", 4)["mfg_smmu"]
    require(mali.cells("reg") == [0, 0x13000000, 0, 0x480000] and
            smmu == [0, 0x13a00000, 0, 0x200000], "unexpected K70U GPU translation windows")
    print("Mali and MFG SMMU windows match")
    gpu, = (n for n in tree.walk() if n.name.startswith("gpueb@"))
    wrapper, = (n for n in tree.walk() if n.name == "gpufreq-wrapper")
    require(wrapper.cells("gpufreq-bringup") == [0] and
            gpu.cells("gpueb-support") == wrapper.cells("gpueb-support") == [1],
            "unexpected GPUEB power control mode")
    reserved, = (n for n in tree.children if n.name == "reserved-memory")
    shared, = (n for n in reserved.children if n.name.endswith("-me_GPUEB_SHARED"))
    base = wide(gpu.cells("gpueb_mem_addr"))
    size = wide(gpu.cells("gpueb_mem_size"))
    require("no-map" in shared.properties and base == wide(shared.cells("reg")[:2])
            and size == wide(shared.cells("reg")[2:]), "GPUEB reservation mismatch")
    blocks = named_rows(gpu, "gpueb-mem-table", "gpueb-mem-name-table", 2)
    # GPUFREQ uses the first size cell and the beginning of the carveout.
    block_id, length = blocks["MEM_ID_GPUFREQ"]
    require(next(iter(blocks)) == "MEM_ID_GPUFREQ" and block_id == 0 and
            0 < length <= size, "invalid GPUFREQ shared status block")

    regs = named_rows(gpu, "reg", "reg-names", 4)
    gpr = regs["gpueb_gpr_base"]
    require(wide(gpr[2:]) >= 14 * 4, "missing GPUEB GPR13")
    gpr13 = wide(gpr[:2]) + 13 * 4
    tx_status, rx_status = (wide(regs[key][:2]) for key in ("mbox0_send", "mbox0_recv"))
    mem = regs["mbox0_base"]
    start = wide(mem[:2])
    slots, = gpu.cells("mbox-size")
    require(gpu.cells("mbox-count") == [1] and gpu.cells("slot-size") == [4] and
            wide(mem[2:]) == slots * 4, "unsupported GPUEB mailbox")
    # gpueb_mbox_setup_pin_table packs sends then receives in FDT order.
    pos = 0
    endpoints = {}
    for direction, width in (("send", 3), ("recv", 5)):
        table = named_rows(gpu, direction+"-table", direction+"-name-table", width)
        for label, row in table.items():
            channel, box, count = row[:3]
            require(box == 0 and count and pos+count <= slots, "invalid mailbox extent")
            if label == "IPI_ID_GPUFREQ":
                endpoints[direction] = channel, pos, count
            pos += count
    tx, rx = endpoints["send"], endpoints["recv"]
    require(tx[0] == rx[0] and tx[0] < 32 and tx[2] == rx[2] == 8,
            "unexpected GPUFREQ message layout")
    print(f"GPUEB shared [{base:#x},{base+size:#x}) GPUFREQ bytes={length}")
    total = sum(row[1] for row in blocks.values())
    if total > size:
        print(f"warning: memory table exceeds reserved size by {total-size} bytes, leave log unmapped")
    print(f"GPR13={gpr13:#x} send={tx_status:#x} recv={rx_status:#x}")
    require((gpr13, tx_status, rx_status, tx[0]) == (0x13c4fd50, 0x13c62000, 0x13c62078, 1),
            "registers disagree with K70U BoardMeters")
    require(start + tx[1]*4 == 0x13c4fd90 and start + rx[1]*4 == 0x13c4fe68 and
            base == 0x7fe70000 and length == 0x4000,
            "message slots or GPUFREQ status block disagree with K70U Gpueb.h")
    print(f"mailbox [{start:#x},{start+slots*4:#x}) used={pos}/{slots} words")
    for label, (channel, offset, count) in endpoints.items():
        print(f"{label} channel={channel} word={offset} bytes={4*count} PA={start+offset*4:#x}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("core", type=Path, help="UniXNU checkout")
    args = parser.parse_args()
    sys.path.insert(0, str(args.core / "scripts"))
    from unixnu.devicetree import read_fdt
    inventory(read_fdt(sys.stdin.buffer.read()))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError) as exc:
        sys.exit(f"GPUEB: {exc}")
