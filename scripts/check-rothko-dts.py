#!/usr/bin/env python3
"""Compile the public K70U board tree and check it against the ArmCpu policy."""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def check(soc, tmp):
    blob = tmp / "rothko.dtb"
    subprocess.run(["dtc", "-i", soc / "dts", "-I", "dts", "-O", "dtb",
                    "-o", blob, ROOT / "dts/rothko.dts"], check=True)

    def get(node, prop, kind="u"):
        raw = subprocess.check_output(["fdtget", "-t", kind, blob, node, prop], text=True)
        return raw.split() if kind == "s" else [int(x) for x in raw.split()]

    def expect(node, prop, values):
        actual = get(node, prop, "s" if isinstance(values[0], str) else "u")
        require(actual == values, f"{node} {prop}: expected {values}, found {actual}")

    expect("/", "compatible", ["xiaomi,rothko", "mediatek,mt6989"])
    expect("/soc", "display", [1220, 2712, 32])
    expect("/soc", "ufs", [0, 0x112b0000, 0, 0x2a00])
    expect("/cpus", "cpu-count", [8])
    expect("/cpus", "timebase-frequency", [13000000])
    expect("/timer", "clock-frequency", [13000000])
    expect("/psci", "method", ["smc"])
    gic = "/interrupt-controller@c400000"
    expect(gic, "compatible", ["arm,gic-v3"])
    expect(gic, "reg", [0, 0xc400000, 0, 0x40000, 0, 0xc440000, 0, 0x200000])
    expect(gic, "redistributor-stride", [0, 0x20000])
    expect("/timer", "interrupt-parent", get(gic, "phandle"))
    nodes = subprocess.check_output(["fdtget", "-l", blob, "/cpus"], text=True).split()
    ids = []
    for name in nodes:
        if name.startswith("cpu@"):
            path = "/cpus/" + name
            expect(path, "enable-method", ["psci"])
            expect(path, "device_type", ["cpu"])
            affinity = int(name[4:], 16)
            expect(path, "reg", [affinity])
            ids.append(affinity)
    require(sorted(ids) == list(range(0, 0x800, 0x100)), f"Unexpected CPU IDs: {ids}")
    # Exercise the real pure helpers. Do not access MMIO or simulate a CPU boot.
    program = """
#include "ArmCpuStartupPolicy.h"
using namespace armcpu_startup;
constexpr uint64_t ids[] = {AFFINITIES};
static_assert(sizeof(ids) / sizeof(ids[0]) == Slots, "CPU slot count");
int main() {
    for (auto a : ids) {
        if (!signalTargetValid(a)) return 1;
        for (auto b : ids) {
            if (resetAffinityMatches(a, b) != (a == b)) return 2;
            if (a != b && sgiZero(a) == sgiZero(b)) return 3;
        }
    }
}
""".replace("AFFINITIES", ", ".join(map(str, ids)))
    binary = tmp / "check-cpu"
    subprocess.run(["c++", "-std=c++17", "-I", ROOT / "drivers/ArmCpu", "-x", "c++",
                    "-", "-o", binary], input=program, text=True, check=True)
    subprocess.run([binary], check=True)
    print("PASS: rothko DTS, 8 distinct ArmCpu reset and SGI targets, PSCI, GICv3, 13 MHz")
    print("Only the board description and host-side helpers were tested.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("soc", type=Path, help="UniXNU-mt6989-common checkout")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        check(args.soc.resolve(), Path(directory))
