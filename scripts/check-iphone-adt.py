#!/usr/bin/env python3
"""Build and inspect a K70U ADT in memory. Synthetic identity, never for boot."""
import argparse
from pathlib import Path
import plistlib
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


def gic_handle(blob):
    """Publish the K70U GIC handle under both the FDT and XNU property names."""
    from unixnu.devicetree import node

    nodes = read_adt(blob)
    path = "/device-tree/arm-io/intc"
    intc = nodes[path]
    handle = intc.get("phandle", b"")
    require(len(handle) == 4 and any(handle) and handle == intc.get("interrupt-parent")
            and intc.get("compatible") == b"arm,gic-v3\0" and "interrupt-controller" in intc
            and intc.get("#interrupt-cells") == struct.pack("<I", 4)
            and len(intc.get("interrupts", b"")) == 16, "Unexpected K70U GIC interrupt topology")
    require(intc.get("AAPL,phandle", handle) == handle and
            all(p == path or props.get("AAPL,phandle") != handle for p, props in nodes.items()),
            "Conflicting XNU interrupt handle")
    require(not any(p.startswith(path + "/") for p in nodes), "Expected a GIC leaf")
    if "AAPL,phandle" in intc:
        return blob

    def encode():
        return node("intc", [(k, v) for k, v in intc.items() if k != "name"])

    original = encode()
    require(blob.count(original) == 1, "Expected one encoded GIC node")
    intc["AAPL,phandle"] = handle
    result = blob.replace(original, encode(), 1)
    require(read_adt(result) == nodes, "Unexpected change outside GIC handle")
    return result


def display_node(blob):
    """Describe a single internal panel without claiming Apple controller resources."""
    from unixnu.devicetree import node

    nodes = read_adt(blob)
    arm = "/device-tree/arm-io"
    intc = arm + "/intc"
    require(arm in nodes and {p for p in nodes if p.startswith(arm + "/")} == {intc}
            and nodes[intc].get("compatible") == b"arm,gic-v3\0",
            "Expected only the K70U GIC under arm-io")

    def props(path):
        return [(k, v) for k, v in nodes[path].items() if k != "name"]

    gic = node("intc", props(intc))
    original = node("arm-io", props(arm), [gic])
    require(blob.count(original) == 1, "Expected a unique arm-io subtree")
    display = {"device_type": b"display-subsystem\0", "compatible": b"xiaomi,rothko-display\0"}
    panel = node("disp0", display.items())
    updated = node("arm-io", props(arm), [gic, panel])
    result = blob.replace(original, updated, 1)
    nodes[arm + "/disp0"] = {"name": b"disp0\0", **display}
    require(len(result) <= 0x4000 and read_adt(result) == nodes,
            "Display node exceeds the ADT budget or changed another node")
    return result


def verify(tree, blob, *, trust=False, root_uuid=None, ramdisk=False):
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
    memory_map = paths["/chosen/memory-map"]
    if trust:
        require(memory_map.get("TrustCache") == bytes(16), "Expected empty trust cache handoff")
    if root_uuid is None:
        require("root-matching" not in chosen, "Unexpected root selector")
    else:
        raw = chosen.get("root-matching", b"")
        require(root_uuid == "2913A3C9-CACD-44DB-A47E-90F19C3610A5" and
                raw.endswith(b"\0") and raw.count(b"\0") == 1 and "boot-uuid" not in chosen,
                "Unexpected 24B156 OS volume selector")
        selector = plistlib.loads(raw[:-1], fmt=plistlib.FMT_XML)
        require(selector == {"IOProviderClass": "IOMedia", "IOPropertyMatch": {"UUID": root_uuid}},
                "Invalid root-matching dictionary")
    expected = {"name", "TrustCache"} if trust else {"name"}
    if ramdisk:
        require(memory_map.get("RAMDisk") == bytes(16), "Expected empty RAMDisk handoff")
        expected.add("RAMDisk")
    require(set(memory_map) == expected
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


def android_table(path, vendor, read_fdt):
    """Read one FDT from an Android v0 DT table without extracting a ramdisk."""
    with path.open("rb") as stream:
        stream.seek(0, 2)
        size = stream.tell()
        stream.seek(0)
        base, limit = 0, size
        if vendor:
            head = stream.read(2128)
            magic, ver, page = struct.unpack_from("<8sII", head)
            require((magic, ver, page) == (b"VNDRBOOT", 4, 4096), "Expected K70U vendor_boot v4")
            ramdisk, = struct.unpack_from("<I", head, 24)
            header, limit = struct.unpack_from("<II", head, 2096)
            base = page + ((ramdisk + page - 1) // page) * page
            require(header == len(head) and base + limit <= size, "Invalid vendor DTB bounds")
            stream.seek(base)
        magic, total, hdr, stride, count, entries, _, version = struct.unpack(">8I", stream.read(32))
        require((magic, version, hdr, stride, count) == (0xd7b7ab1e, 0, 32, 32, 1)
                and hdr <= entries and entries + stride <= total <= limit,
                "Expected a single-entry Android DT table v0")
        stream.seek(base + entries)
        length, offset = struct.unpack(">II", stream.read(8))
        require(entries + stride <= offset and offset + length <= total
                and 40 <= length <= 16 * 1024 * 1024, "Out-of-range Android DT entry")
        stream.seek(base + offset)
        return read_fdt(stream.read(length))


def child(node, name):
    matches = [n for n in node.children if n.name == name]
    require(len(matches) == 1, f"Missing or ambiguous node: {name}")
    return matches[0]


def compare_android(images, tree, blob, read_fdt):
    """Compare base hardware with the generated ADT. Do not apply runtime fixups."""
    base = android_table(images / "vendor_boot.img", True, read_fdt)
    overlay = android_table(images / "dtbo.img", False, read_fdt)
    nodes = read_adt(blob)
    require("MT6989" in base.strings("model"), "Unexpected vendor DTB")
    cpus = [n for n in child(base, "cpus").children if n.name.startswith("cpu@") and n.enabled()]
    require(len(cpus) == 8, "Expected 8 enabled vendor CPU nodes")
    timer = child(base, "timer")
    require(timer.cells("interrupts") == child(tree, "timer").cells("interrupts"),
            "Timer interrupt specifiers differ")
    hz = timer.scalar("clock-frequency")
    for i, cpu in enumerate(cpus):
        output = nodes[f"/device-tree/cpus/cpu{i}"]
        require(cpu.strings("enable-method") == ["psci"]
                and output["reg"] == struct.pack("<I", cpu.scalar("reg"))
                and output["timebase-frequency"] == struct.pack("<I", hz),
                f"Vendor {cpu.name} and ADT cpu{i} differ")
    require(child(base, "psci").properties["method"] == nodes["/device-tree/psci"]["method"],
            "PSCI conduit differs")
    gic = child(base, "interrupt-controller@c400000")
    public = child(tree, gic.name)
    for key in ("reg", "compatible", "interrupts"):
        require(gic.properties[key] == public.properties[key], f"GIC {key} differs")
    soc = child(base, "soc")
    require(child(soc, "ufshci@112b0000").cells("reg") == child(tree, "soc").cells("ufs"),
            "UFS register window differs")
    print(f"Vendor base and board: 8 CPU reg values, PSCI, GIC, {hz} Hz timer and UFS window agree")
    # Resolve only the named fragment targets. A full overlay merge and boot-time
    # reservations are deliberately outside the scope of this comparison.
    def fragment(symbol, controller):
        require(child(base, "__symbols__").strings(symbol) == ["/soc/" + controller],
                f"Wrong {symbol} controller")
        child(soc, controller)
        refs = child(overlay, "__fixups__").strings(symbol)
        names = [ref.split(":")[0].lstrip("/") for ref in refs if ref.endswith(":target:0")]
        require(len(names) == 1, f"Ambiguous {symbol} overlay")
        return child(child(overlay, names[0]), "__overlay__")

    panel = fragment("dsi0", "dsi0@1420a000")
    touch = child(fragment("spi6", "spi6@11016000"), "xiaomi_touch@0")
    require(touch.enabled() and touch.scalar("reg") == 0, "SPI6.0 touch is disabled")
    factor = touch.scalar("focaltech,super-resolution-factors")
    width, height, _ = child(tree, "soc").cells("display")
    require(factor > 0 and touch.cells("focaltech,display-coords") ==
            [0, 0, width * factor - 1, height * factor - 1], "FocalTech axes differ from display")
    panels = [n.name for n in panel.children if n.name.startswith("panel") and n.enabled()]
    print(f"DSI0 candidates {panels}, SPI6.0 limit {touch.scalar('spi-max-frequency')} Hz, "
          f"{touch.scalar('focaltech,max-touch-number')} slots, {factor} units/pixel")
    print("Static memory reg matches board:",
          child(base, "memory@40000000").cells("reg") == child(tree, "memory@40000000").cells("reg"))
    print("Static trees only. Live reservations and driver bindings are not inferred.")


def check(deps, dtb, output, images):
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
        blob = gic_handle(generate(dtb, config, unique_chip_id=TEST_ID))
        count = verify(tree, blob)
        # Exercise the opt-in variant in memory. Keep the ordinary test output unchanged.
        panel = display_node(blob)
        require(read_adt(panel)["/device-tree/arm-io/disp0"] == {
            "name": b"disp0\0", "device_type": b"display-subsystem\0",
            "compatible": b"xiaomi,rothko-display\0"}, "Invalid panel properties")
        try:
            display_node(panel)
        except ValueError:
            pass
        else:
            raise ValueError("A duplicate display was accepted")
        if images:
            compare_android(images, tree, blob, read_fdt)
    except Error as exc:
        raise ValueError(str(exc)) from exc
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
    parser.add_argument("--android-images", type=Path, help="Read local vendor_boot.img and dtbo.img")
    args = parser.parse_args()
    try:
        check(args.deps.resolve(), args.dtb, args.output, args.android_images)
    except (OSError, ValueError, KeyError, struct.error, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"FAIL: {exc}\n")
