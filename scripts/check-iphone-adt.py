#!/usr/bin/env python3
"""Build and inspect a K70U ADT in memory. Synthetic identity, never for boot."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]
CORE = "988d8affbe863b62a4101cef5164b8acfd1e555e"
PROFILE = "ios-27.2.1-24B156"
TEST_ID = "01"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args])


def read_adt(blob):
    """Read back one complete ADT independently of the upstream encoder."""
    nodes = {}

    def visit(pos, parent, depth):
        require(depth < 16 and pos + 8 <= len(blob), "Invalid node header")
        count, children = struct.unpack_from("<II", blob, pos)
        pos += 8
        props = {}
        for _ in range(count):
            key, size = struct.unpack_from("<32sI", blob, pos)
            pos += 36
            key = key.partition(b"\0")[0].decode("ascii")
            require(key and key not in props and pos + size <= len(blob), "Invalid ADT property")
            props[key] = blob[pos:pos + size]
            pos += (size + 3) & ~3
        name = props["name"].decode("ascii")
        require(name.endswith("\0") and "/" not in name and "\0" not in name[:-1], "Bad ADT name")
        path = parent + "/" + name[:-1]
        require(path not in nodes, f"Duplicate node {path}")
        nodes[path] = props
        for _ in range(children):
            pos = visit(pos, path, depth + 1)
        return pos

    require(visit(0, "", 0) == len(blob), "Incomplete ADT or trailing bytes")
    return nodes


def verify(tree, blob):
    nodes = read_adt(blob)
    root = "/device-tree"
    paths = {path.removeprefix(root): props for path, props in nodes.items()}
    device, chosen, product = paths[""], paths["/chosen"], paths["/product"]
    require(tree.strings("compatible") == ["xiaomi,rothko", "mediatek,mt6989"]
            and device["compatible"] == b"V54AP\0" + tree.properties["compatible"]
            and device["model"] == b"iPhone18,2\0" and device["target-type"] == b"V54\0"
            and product["artwork-device-idiom"] == b"phone\0"
            and product["app-macho-architecture"] == b"arm64e\0", "Wrong iPhone identity")
    require(len(chosen["random-seed"]) == 256
            and chosen["unique-chip-id"] == struct.pack("<Q", int(TEST_ID, 16))
            and chosen["chip-id"] == struct.pack("<I", 0x8150)
            and chosen["board-id"] == struct.pack("<I", 14), "Unexpected /chosen identity")
    require("root-matching" not in chosen and set(paths["/chosen/memory-map"]) == {"name"}
            and not any(k.startswith("darwinboot-") for k in chosen), "Unexpected boot mapping")

    hw = {entry.name: entry for entry in tree.children if entry.enabled()}
    memory = hw["memory@40000000"]
    require(memory.cells("reg") == [0, 0x40000000, 1, 0xc0000000]
            and chosen["dram-base"] == struct.pack("<Q", 0x40000000)
            and chosen["dram-size"] == struct.pack("<Q", 0x1c0000000), "Unexpected DTS memory range")
    cpus = hw["cpus"]
    active = [cpu for cpu in cpus.children if cpu.enabled()]
    require(len(active) == cpus.scalar("cpu-count") == 8 and cpus.scalar("timebase-frequency") == 13000000
            and hw["timer"].scalar("clock-frequency") == 13000000, "Wrong CPU count or timer")
    for i, cpu in enumerate(active):
        out = paths[f"/cpus/cpu{i}"]
        cluster = "E" if i < 4 else "P"
        require(cpu.cells("reg") == [i << 8] and out["reg"] == struct.pack("<I", i << 8)
                and out["compatible"] == cpu.properties["compatible"]
                and cpu.strings("unixnu,cluster-type") == [cluster]
                and out["cluster-type"] == struct.pack("<I", ord(cluster))
                and out["state"] == (b"waiting\0" if i else b"running\0")
                and out["timebase-frequency"] == struct.pack("<I", 13000000), f"CPU {i} mismatch")
    require(hw["psci"].strings("method") == ["smc"] and paths["/psci"]["method"] == b"smc\0",
            "PSCI method mismatch")

    # ArmCpu::mapGic translates offsets through the parent bus before mapping.
    gic = hw["interrupt-controller@c400000"]
    intc = paths["/arm-io/intc"]
    child, parent, window = struct.unpack("<3Q", paths["/arm-io"]["ranges"])
    regs = struct.unpack("<4Q", intc["reg"])
    require(intc["compatible"] == gic.properties["compatible"] == b"arm,gic-v3\0"
            and gic.cells("redistributor-stride") == [0, 0x20000]
            and intc["redistributor-stride"] == struct.pack("<Q", 0x20000), "GICv3 mismatch")
    for i, (base, size) in enumerate(((0xc400000, 0x40000), (0xc440000, 0x200000))):
        offset, length = regs[2*i:2*i+2]
        require(gic.cells("reg")[4*i:4*i+4] == [0, base, 0, size]
                and child <= offset and offset + length <= child + window
                and (parent + offset - child, length) == (base, size), "GIC address mismatch")
    require({p for p in paths if p.startswith("/arm-io/")} == {"/arm-io/intc"},
            "Unexpected peripheral in the CPU-only ADT")
    return len(nodes)


def check(deps, dtb, output):
    ref = tomllib.loads((ROOT / "iphone-reference.toml").read_text(encoding="utf8"))["iphone_reference"]
    core, donor = deps / "core", deps / "diting"
    for repo, pin in ((core, CORE), (donor, ref["revision"])):
        require(git(repo, "rev-parse", "HEAD").decode().strip() == pin, f"Wrong revision: {repo}")
    require(not git(core, "status", "--porcelain", "--", "scripts/unixnu"), "Modified core scripts")
    board = tomllib.loads((ROOT / "board.toml").read_text(encoding="utf8"))
    profile = tomllib.loads(git(donor, "show", f"{ref['revision']}:{ref['path']}").decode())
    require(board["board"]["name"] == "rothko" and board["board"]["os_profile"] == PROFILE
            and profile["os"]["name"] == PROFILE and profile["os"]["arch"] == "arm64e"
            and profile["os"]["xnu_revision"] == ref["xnu_revision"]
            and profile["ipsw"]["build"] == board["ipsw"]["build"] == "24B156", "Wrong OS profile")
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(core / "scripts"))
    from unixnu.devicetree import generate, read_fdt
    from unixnu.profiles import merge
    from unixnu.util import Error

    # Mirror the pinned resolver's single board override. The full resolver
    # independently enforces this same invariant in resolve-iphone.py.
    config = merge(profile, board)
    require(config["os_overrides"][PROFILE] == {"remove": ["payload.adt.root_match_volume_uuid"]},
            "Review changed OS overrides before using this isolated ADT test")
    config["payload"]["adt"].pop("root_match_volume_uuid", None)
    try:
        tree = read_fdt(dtb.read_bytes())
        blob = generate(dtb, config, unique_chip_id=TEST_ID)
    except Error as exc:
        raise ValueError(str(exc)) from exc
    count = verify(tree, blob)
    if output:
        require(not output.resolve().is_relative_to(ROOT) and output.name.endswith(".test.adt"),
                "Output must be a new *.test.adt file outside the device repository")
        with output.open("xb") as stream:
            stream.write(blob)
    print(f"PASS: {len(blob)} bytes, {count} nodes, iPhone18,2 arm64e, 8 CPUs, PSCI, GICv3, 13 MHz")
    print("Synthetic identity for offline testing only. Never deploy this ADT.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("deps", type=Path, help="Directory with pinned core and diting checkouts")
    parser.add_argument("dtb", type=Path, help="Compiled public rothko.dts")
    parser.add_argument("--output", type=Path, help="Optional new *.test.adt outside the repository")
    args = parser.parse_args()
    try:
        check(args.deps.resolve(), args.dtb, args.output)
    except (OSError, ValueError, KeyError, struct.error, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"FAIL: {exc}\n")
