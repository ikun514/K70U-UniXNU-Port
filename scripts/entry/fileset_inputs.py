#!/usr/bin/env python3
"""Read-only K70U iPhone fileset input and space check. No downloads or device writes."""
import argparse
import plistlib
import re
import sys
import tomllib
from pathlib import Path


CPU_PAGE_SIZE = 16384


def require(condition, msg):
    if not condition:
        raise ValueError(msg)


def check(core, profile, manifest, kernelcache, native):
    sys.path.insert(0, str(core / "kits" / "XnuPrelink"))
    from kc_image import Image
    from fileset_emit import dependency_closure
    from fileset_layout import Layout

    board = tomllib.loads((Path(__file__).resolve().parents[2] / "board.toml").read_text("utf8"))
    os = tomllib.loads(profile.read_text("utf8"))
    spec = board["ipsw"]
    for key in ("product", "version", "build", "device_class", "board_id", "chip_id"):
        require(os["ipsw"][key] == spec[key], f"profile mismatch: {key}")
    info = plistlib.loads(manifest.read_bytes())
    require(info["ProductVersion"] == spec["version"] and
            info["ProductBuildVersion"] == spec["build"] and
            spec["product"] in info["SupportedProductTypes"], "restore identity")
    selected = [item for item in info["BuildIdentities"]
                if item["Info"]["DeviceClass"] == spec["device_class"] and
                item["Info"]["Variant"] == os["ipsw"]["variant"] and
                int(item["ApBoardID"], 0) == spec["board_id"] and
                int(item["ApChipID"], 0) == spec["chip_id"]]
    require(len(selected) == 1, "expected one V54AP identity")
    parts = selected[0]["Manifest"]
    for k in spec["fetch"]:
        require(parts[k]["Info"]["Path"], f"missing {k}")
    print(spec["product"], spec["version"], spec["build"], parts["KernelCache"]["Info"]["Path"])
    for k in ("OS", "Cryptex1,SystemOS", "Cryptex1,AppOS"):
        print(k, parts[k]["Info"]["Path"])

    cache = Image(kernelcache.read_bytes())
    image = Image(native.read_bytes())
    require(cache.kind == 12 and image.kind == 2, "expected MH_FILESET and MH_EXECUTE")
    match = re.search(rb"Darwin Kernel Version [^\0]{0,210}?xnu-([0-9.]+)", cache.data)
    require(match, "missing XNU version in stock kernel")
    require(b"Darwin Kernel Version " + os["os"]["darwin"].encode() + b":" in image.data,
            "native Darwin version differs from profile")
    print("stock XNU", match[1].decode("ascii"), "native Darwin", os["os"]["darwin"])
    roots = os["kernel"]["prelink"]["roots"]
    require(len(roots) == len(set(roots)) and set(roots) <= cache.entries.keys(),
            "profile roots missing or duplicated")
    members = dependency_closure(cache, roots)
    kpis = members - cache.entries.keys()
    require(all(item.startswith("com.apple.kpi.") for item in kpis), "missing executable dependency")
    layout = Layout(cache, image, members, page_size=CPU_PAGE_SIZE)
    layout.validate()
    print(f"{len(cache.entries)} fileset entries, {len(roots)} roots, "
          f"{len(members)-len(kpis)} executable dependencies including roots, {len(kpis)} KPIs")
    print(f"{CPU_PAGE_SIZE // 1024} KiB layout {layout.size:#x}, current diagnostic window {24 << 20:#x}")
    print("Layout only. No symbol binding, root volume mount, or user-space boot.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("core", "profile", "manifest", "kernelcache", "native"):
        cli.add_argument(name, type=Path)
    check(**vars(cli.parse_args()))
