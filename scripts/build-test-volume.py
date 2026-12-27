#!/usr/bin/env python3
"""Create an offline FAT32 fixture and measure its K70U v4 transport budget."""
import argparse
from pathlib import Path
import runpy
import struct
import tomllib

from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS

ROOT = Path(__file__).resolve().parents[1]
MIB = 1024 * 1024
VOLUME = 40 * MIB
BASE = "/EFI/UniXNU"


def require(value, message):
    if not value:
        raise ValueError(message)


def carrier(images):
    def header(name):
        with (images / (name + ".img")).open("rb") as f:
            return f.read(4096)

    vendor, init, boot = map(header, ["vendor_boot", "init_boot", "boot"])
    require(vendor[:8] == b"VNDRBOOT" and struct.unpack_from("<II", vendor, 8) == (4, 4096),
            "Expected v4 vendor boot with 4 KiB pages")
    for h in (init, boot):
        require(h[:8] == b"ANDROID!" and struct.unpack_from("<I", h, 40)[0] == 4,
                "Expected v4 boot and init_boot")
    vendor_size, = struct.unpack_from("<I", vendor, 24)
    init_size, = struct.unpack_from("<I", init, 12)
    require(0 < vendor_size < 64*MIB and 0 < init_size < 8*MIB, "Unexpected ramdisk sizes")
    aligned = sum((n + 4095) & ~4095 for n in (vendor_size, init_size, VOLUME))
    require(aligned < 113*MIB, "Exceeds historical initrd reservation")
    print(f"Vendor + test + init ramdisks (page-rounded): {aligned} bytes")
    print(f"Historical 113 MiB envelope margin before bootconfig: {113*MIB-aligned} bytes")
    print(f"64 MiB boot space after v4 header and volume: {64*MIB-4096-VOLUME} bytes")


def build(kernel, adt, output, images):
    require(output.name.endswith(".test.fat") and not output.resolve().is_relative_to(ROOT),
            "Choose a new *.test.fat outside the checkout")
    require(adt.name.endswith(".test.adt"), "Only use the synthetic test ADT")
    with kernel.open("rb") as stream:
        magic, cpu, sub, kind = struct.unpack("<IIII", stream.read(16))
    require((magic, cpu, sub & 0xffffff, kind) == (0xfeedfacf, 0x100000c, 2, 2),
            "Expected a native arm64e executable")
    read_adt = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    nodes = read_adt(adt.read_bytes())
    chosen = nodes["/device-tree/chosen"]
    require(chosen["unique-chip-id"] == struct.pack("<Q", 1) and "root-matching" not in chosen
            and nodes["/device-tree"]["model"] == b"iPhone18,2\0"
            and nodes["/device-tree/product"]["artwork-device-idiom"] == b"phone\0"
            and set(nodes["/device-tree/chosen/memory-map"]) == {"name"}, "Unexpected ADT")
    if images:
        carrier(images)
    config = ROOT / "package/unixnu.toml"
    files = {"unixnu.toml": config, "Payloads/kernel.macho": kernel, "Payloads/kernel.macho.adt": adt}
    require(sum(f.stat().st_size for f in files.values()) < VOLUME - 2*MIB, "Payload too large")
    with output.open("xb") as stream:
        stream.truncate(VOLUME)
    fat = PyFat()
    fat.mkfs(str(output), PyFat.FAT_TYPE_FAT32, size=VOLUME, label="K70UTEST")
    fat.close()
    with PyFatFS(str(output)) as volume:
        volume.makedirs(BASE + "/Payloads")
        for name, source in files.items():
            with source.open("rb") as stream:
                volume.upload(BASE + "/" + name, stream)
    with PyFatFS(str(output), read_only=True) as volume:
        config = tomllib.loads(volume.readbytes(BASE + "/unixnu.toml").decode())
        entry, = config["entry"]
        require(entry["id"] == config["boot"]["default"] and entry["type"] == "xnu"
                and entry["path"] == "Payloads/kernel.macho", "Wrong menu entry")
        for suffix in ("", ".adt"):
            name = entry["path"] + suffix
            require(volume.getsize(BASE + "/" + name) == files[name].stat().st_size,
                    f"Bad FAT directory size for {name}")
    print("FAT32 test volume: menu resolves to kernel and ADT. Never flash this file.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("kernel", "adt", "output"):
        cli.add_argument(key, type=Path)
    cli.add_argument("--android-images", type=Path, help="Local K70U v4 images for capacity planning")
    args = cli.parse_args()
    build(args.kernel, args.adt, args.output, args.android_images)
