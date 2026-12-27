#!/usr/bin/env python3
"""Check service and storage matching metadata for the K70U development fileset."""
import argparse
import plistlib
from pathlib import Path
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
SERVICE = "IOAESAccelerator"
FAMILY = "com.apple.iokit.IOCryptoAcceleratorFamily"


def media_inventory(bundles):
    """Check the specific 24B156 storage chain on unpartitioned APFS containers."""
    def personality(identifier, name):
        candidates = [b for b in bundles if b.get("CFBundleIdentifier") == identifier]
        if len(candidates) != 1:
            return {}
        return candidates[0].get("IOKitPersonalities", {}).get(name, {})

    family = "com.apple.iokit.IOStorageFamily"
    apfs = "com.apple.filesystems.apfs"
    block = personality(family, "IOBlockStorageDriver")
    disk = personality(apfs, "AppleAPFSContainerSchemeWholeDisk")
    volume = personality(apfs, "AppleAPFSVolumeBSDClient")
    return {
        "Generic IOBlockStorageDevice match": (
            block.get("IOClass") == "IOBlockStorageDriver"
            and block.get("IOProviderClass") == "IOBlockStorageDevice"
            and block.get("IOPropertyMatch") == {"device-type": "Generic"}),
        "whole IOMedia APFS scheme match": (
            disk.get("IOClass") == "AppleAPFSContainerScheme"
            and disk.get("IOProviderClass") == "IOMedia"
            and disk.get("IOMatchCategory") == "IOStorage"
            and disk.get("IOPropertyMatch") == [{"Whole": True}]
            and disk["IOPropertyMatch"][0]["Whole"] is True),
        "APFS volume BSD client on IOBSD": (
            volume.get("IOClass") == "AppleAPFSVolumeBSDClient"
            and volume.get("IOProviderClass") == "AppleAPFSVolume"
            and volume.get("IOResourceMatch") == "IOBSD"),
    }


def inventory(board, catalog, bundles):
    profile = board["board"]["os_profile"]
    selected = board["components"]["include"]
    component, = (c for c in catalog["component"] if c["id"] == "SoftwareAES")
    classes = sorted({bundle["CFBundleIdentifier"] for bundle in bundles
                      for value in bundle.get("IOKitPersonalities", {}).values()
                      if value.get("IOClass") == SERVICE})
    return {
        "target profile": profile,
        **media_inventory(bundles),
        "accelerator family present": any(b.get("CFBundleIdentifier") == FAMILY for b in bundles),
        "exact IOClass declarations": classes,
        "SoftwareAES in board includes": component["id"] in selected,
        "profile listed by SoftwareAES": profile in component.get("os_abi", []),
        "catalog profiles": component.get("os_abi", []),
    }


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("core", type=Path)
    cli.add_argument("fileset", type=Path)
    args = cli.parse_args()
    sys.path.insert(0, str(args.core / "kits" / "XnuPrelink"))
    from kc_image import Image
    image = Image(args.fileset.read_bytes())
    if image.kind != 12:
        cli.error("expected a prelinked MH_FILESET")
    segment, = (s for s in image.segments if s["name"] == "__PRELINK_INFO")
    offset, size = segment["fileoff"], segment["filesize"]
    if not (0 < size <= len(image.data) - offset and offset >= 0):
        cli.error("invalid prelink info range")
    plist = plistlib.loads(image.data[offset:offset + size].rstrip(b"\0"))
    result = inventory(tomllib.loads((ROOT / "board.toml").read_text("utf8")),
                       tomllib.loads((args.core / "components.toml").read_text("utf8")),
                       plist["_PrelinkInfoDictionary"])
    for name, value in result.items():
        print(f"{name} = {value}")
    print("Metadata only. Subclasses and runtime service publication require device evidence.")


if __name__ == "__main__":
    main()
