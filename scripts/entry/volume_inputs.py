#!/usr/bin/env python3
"""Identify the public volume metadata in a local 24B156 IPSW directory.

Only inspect file types and restore requirements. This cannot verify trust.
"""
import argparse
from pathlib import Path
import plistlib

TYPES = {"SystemVolume": b"isys", "Cryptex1,SystemVolume": b"cssy", "Cryptex1,AppVolume": b"casy"}


def fields(data):
    def item(offset, tag):
        if offset + 2 > len(data) or data[offset] != tag:
            raise ValueError("unexpected DER type")
        size = data[offset+1]
        offset += 2
        if size >= 128:
            n = size & 127
            if not 1 <= n <= 4 or offset+n > len(data) or not data[offset]:
                raise ValueError("invalid DER length")
            size = int.from_bytes(data[offset:offset+n], "big")
            offset += n
            if size < 128:
                raise ValueError("non-minimal DER length")
        if offset + size > len(data):
            raise ValueError("truncated DER")
        return offset, offset+size

    pos, end = item(0, 0x30)
    if end != len(data):
        raise ValueError("trailing data")
    items = []
    for tag in (0x16, 0x16, 0x16, 4):
        start, pos = item(pos, tag)
        items.append(data[start:pos])
    if pos != end or items[0] != b"IM4P":
        raise ValueError("expected bare IM4P")
    return items[1], len(items[3])


def inspect(folder):
    m = plistlib.loads((folder / "BuildManifest.plist").read_bytes())
    if (m["ProductBuildVersion"], m["ProductVersion"]) != ("24B156", "27.2.1") or (
            "iPhone18,2" not in m["SupportedProductTypes"]):
        raise ValueError("require iPhone18,2 24B156")
    variants = []
    for variant in ("Customer Erase Install (IPSW)", "Customer Upgrade Install (IPSW)"):
        entry, = (e for e in m["BuildIdentities"] if e["Info"]["DeviceClass"] == "v54ap"
                  and e["Info"]["Variant"] == variant)
        variants.append(entry["Manifest"])
    for label, expected in TYPES.items():
        info = [v[label]["Info"] for v in variants]
        if info[0]["Path"] != info[1]["Path"] or not all(i.get("Personalize") is True for i in info):
            raise ValueError("restore variants disagree")
        path = folder / Path(info[0]["Path"]).name
        if path.stat().st_size != 229:
            raise ValueError("unexpected volume payload size")
        tag, length = fields(path.read_bytes())
        if tag != expected or length != 208:
            raise ValueError("unexpected 24B156 component")
        print(label, tag.decode(), length, "bytes, both restore variants require personalization")
    print("Standalone IM4P only. No personalized IM4M in these files. No trust decision.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    inspect(parser.parse_args().folder)
