#!/usr/bin/env python3
"""Check service and storage matching metadata for the K70U development fileset."""
import argparse
import plistlib
from pathlib import Path
import struct
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
SERVICE = "IOAESAccelerator"
FAMILY = "com.apple.iokit.IOCryptoAcceleratorFamily"
STORAGE_SIZES = {"IOBlockStorageDevice": 144, "IOBlockStorageDriver": 344,
                 "IOMedia": 208, "IOMediaBSDClient": 176}


def storage_sizes(image):
    """Read just the four 24B156 allocation sites observed at F25 registration."""
    ident = "com.apple.iokit.IOStorageFamily"
    if image.kind != 12 or ident not in image.entries:
        raise ValueError("expected an MH_FILESET containing IOStorageFamily")
    member = type(image)(image.data, image.entries[ident][1])
    section, = (s for s in member.sections
                if (s["segment"], s["name"]) == ("__DATA_CONST", "__kalloc_type"))
    # 24B156 arm64e kalloc_type_view: zone_view.zv_name at +16, kt_size at +44.
    if member.kind != 11 or not section["size"] or section["size"] % 64:
        raise ValueError("unexpected IOStorageFamily allocation metadata")
    records = member.read(section["va"], section["size"])
    fixups = image.fixups()
    sizes = {}
    for offset in range(0, len(records), 64):
        name = fixups.get(section["va"] + offset + 16)
        if not name:
            raise ValueError("missing allocation site name")
        site = member.cstring(name[0])
        if not site or not site.startswith("site.") or site[5:] not in STORAGE_SIZES:
            continue
        key = site[5:]
        if key in sizes:
            raise ValueError(f"duplicate allocation site for {key}")
        sizes[key], = struct.unpack_from("<I", records, offset + 44)
    return sizes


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
    cli.add_argument("--compare-storage", type=Path, metavar="ORIGINAL_KC",
                     help="check allocation sizes against the original 24B156 kernel collection")
    args = cli.parse_args()
    sys.path.insert(0, str(args.core / "kits" / "XnuPrelink"))
    from kc_image import Image
    image = Image(args.fileset.read_bytes())
    if image.kind != 12:
        cli.error("expected a prelinked MH_FILESET")
    if args.compare_storage:
        try:
            original = storage_sizes(Image(args.compare_storage.read_bytes()))
            actual = storage_sizes(image)
        except (ValueError, struct.error) as error:
            cli.error(str(error))
        if original != STORAGE_SIZES:
            cli.error(f"unexpected original 24B156 storage allocation sizes: {original}")
        if actual != original:
            cli.error(f"storage class allocation sizes changed during prelink: {actual}")
        print("24B156 storage allocation bytes (original and development):", actual)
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
