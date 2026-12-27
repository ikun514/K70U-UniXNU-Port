#!/usr/bin/env python3
"""Build a K70U 120 MiB extended Image with a read-only DarwinBoot fileset volume."""
import argparse
import json
from pathlib import Path
import plistlib
import runpy
import struct
import sys
import tempfile
import tomllib

import lz4.block
from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS

from strict_fileset import git, require, verify

ROOT = Path(__file__).resolve().parents[2]
MIB = 1 << 20
BASE = "/EFI/UniXNU/"
TAGS = tuple(f"F{n:02d}" for n in range(1, 24))
CONFIG = b"""version = 1
[boot]
timeout = 8
default = "phone"
[ui]
title = "K70U F01"
[[entry]]
id = "phone"
title = "K70U F01 - DarwinBoot 24B156"
type = "xnu"
path = "Payloads/kernel.macho"
args = "-v"
[[entry]]
id = "reset"
title = "Restart"
type = "action"
action = "reset"
"""


def caches(manifest, im4p_payload):
    info = plistlib.loads(manifest.read_bytes())
    require(info["ProductBuildVersion"] == "24B156" and "iPhone18,2" in info["SupportedProductTypes"],
            "restore build")
    matches = [x for x in info["BuildIdentities"] if x["Info"]["DeviceClass"] == "v54ap"
               and x["Info"]["Variant"] == "Customer Erase Install (IPSW)"]
    require(len(matches) == 1, "unique V54AP identity required")
    items = []
    for part in ("StaticTrustCache", "Cryptex1,SystemTrustCache", "Cryptex1,AppTrustCache"):
        name = matches[0]["Manifest"][part]["Info"]["Path"]
        src = (manifest.parent / name).resolve()
        if not src.exists():
            src = (manifest.parent / Path(name).name).resolve()
        require(src.is_relative_to(manifest.parent.resolve()), "component path outside restore")
        data = im4p_payload(src.read_bytes())
        version, count = struct.unpack_from("<I16xI", data)
        require(version == 2 and len(data) == 24 + count*24, "unsupported cache")
        items.append(data)
    offsets = [16, 16 + len(items[0]), 16 + len(items[0]) + len(items[1])]
    return struct.pack("<4I", 3, *offsets) + b"".join(items)


def inputs(deps, dtb, manifest, *, xnu_handle=False, match_os=False):
    sys.path.insert(0, str(deps / "core/scripts"))
    from unixnu.devicetree import generate, read_fdt
    from unixnu.ipsw import im4p_payload
    from unixnu.profiles import merge
    helper = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))
    pins = tomllib.loads((ROOT / "iphone-reference.toml").read_text("utf8"))["iphone_reference"]
    profile = git(deps / "diting", "show", pins["revision"] + ":" + pins["path"])
    board = tomllib.loads((ROOT / "board.toml").read_text("utf8"))
    reference = tomllib.loads(profile.decode())
    config = merge(reference, board)
    options = config["payload"]["adt"]
    # F20 through F23 exercise the pinned OS selector. It never enables storage.
    root_uuid = None
    if match_os:
        root_uuid = reference["root"]["os_volume_uuid"]
        require(xnu_handle and board["board"]["os_profile"] == reference["os"]["name"]
                == "ios-27.2.1-24B156" and board["ipsw"]["product"] == "iPhone18,2"
                and root_uuid == options.get("root_match_volume_uuid")
                and root_uuid != reference["root"]["systemos_volume_uuid"],
                "inconsistent iPhone OS root selector")
    else:
        options.pop("root_match_volume_uuid", None)
    adt = generate(dtb, config, unique_chip_id=helper["TEST_ID"], trust=True)
    if xnu_handle:
        adt = helper["gic_handle"](adt)
    helper["verify"](read_fdt(dtb.read_bytes()), adt, trust=True, root_uuid=root_uuid)
    return adt, caches(manifest, im4p_payload)


def volume(path, files):
    require(sum(map(len, files.values())) < 94*MIB, "fileset exceeds FAT32 budget")
    with path.open("xb") as f:
        f.truncate(96*MIB)
    fat = PyFat()
    fat.mkfs(str(path), PyFat.FAT_TYPE_FAT32, size=96*MIB, label="K70UTEST")
    fat.close()
    with PyFatFS(str(path)) as fs:
        fs.makedirs(BASE + "Payloads")
        for name, data in files.items():
            fs.writebytes(BASE + name, data)
    with PyFatFS(str(path), read_only=True) as fs:
        for name, data in files.items():
            require(fs.getsize(BASE + name) == len(data), "bad volume entry " + name)
    raw = path.read_bytes()
    require(len(raw) == 96*MIB and raw[71:90] == b"K70UTEST   FAT32   " and raw[13] == 1,
            "unexpected FAT32 geometry")
    return raw


def pack(images, shim, fd, disk, *, tag="F01"):
    helper = runpy.run_path(str(ROOT / "scripts/build-uefi-lab.py"))
    helper["reference"](images)
    require(len(shim) == 4096 and shim[56:60] == b"ARMd" and
            struct.unpack_from("<3Q", shim, 8) == (0, 120*MIB, 10) and
            shim[4080:] == struct.pack("<8sII", b"K70UFAT1", 24*MIB, 96*MIB), "extended shim required")
    require(len(fd) == 2*MIB and struct.unpack_from("<Q4s", fd, 32) == (len(fd), b"_FVH"), "FD header")
    require(len(disk) == 96*MIB, "payload volume size")
    raw = (shim + fd).ljust(24*MIB, b"\0") + disk
    payload = bytearray(helper["MAGIC"])
    for at in range(0, len(raw), 8*MIB):
        block = raw[at:at+8*MIB]
        compressed = lz4.block.compress(block, store_size=False)
        require(lz4.block.decompress(compressed, uncompressed_size=len(block)) == block, "LZ4 extent")
        payload.extend(struct.pack("<I", len(compressed)))
        payload.extend(compressed)
    with (images / "boot.img").open("rb") as f:
        header = bytearray(f.read(4096))
    require(not any(header[44:]) and not any(header[12:16]), "unexpected Android v4 reference")
    require(tag in TAGS, "unknown build")
    token = ("k70u.uefi=3e0d77d:" + tag.lower()).encode()
    header[44:44+len(token)] = token
    struct.pack_into("<I", header, 8, len(payload))
    body = header + payload + bytes(-len(payload) % 4096)
    require(len(body) + 16384 + 69632 <= 64*MIB, "no room for GKI and boot metadata")
    return body


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("deps", "dtb", "manifest", "kernel", "images", "shim", "fd", "output"):
        cli.add_argument(arg, type=Path)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--f23", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="read MT6989 reference clock and IP version on a disabled host")
    mode.add_argument("--f22", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="read powered UFS queue status only after clock and power checks")
    mode.add_argument("--f21", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe TOPCKGEN and UFSCFG_AO at XNU entry without enabling storage")
    mode.add_argument("--f20", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="check the pinned iPhone OS volume match with storage still disabled")
    mode.add_argument("--f19", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe BSD initialization, service names and root discovery")
    mode.add_argument("--f18", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe default IOKit registration and configuration workers")
    mode.add_argument("--f17", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="identify the service requested during top-level publication")
    mode.add_argument("--f16", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe top-level publication and IOKit resource waits")
    mode.add_argument("--f15", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace typed notification dispatch, platform startup and exception class")
    mode.add_argument("--f14", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace driver start and local kernel fault offsets")
    mode.add_argument("--f13", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="use synchronous platform registration and trace matching")
    mode.add_argument("--f12", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe platform and CPU workers across scheduler switches")
    mode.add_argument("--f11", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="use F10 sites with consistent page hints across overlapping text ranges")
    mode.add_argument("--f10", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace VM finalization and the boot stack transition")
    mode.add_argument("--f09", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace IOKit matching, BSD and root device discovery")
    mode.add_argument("--f08", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="use the XNU GIC handle with the F07 trace sites")
    mode.add_argument("--f07", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace the device tree and startup extension registration")
    mode.add_argument("--f06", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace the IOKit bootstrap interval on K70U")
    mode.add_argument("--f05", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace kernel_bootstrap and the first thread on K70U")
    mode.add_argument("--f04", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace arm_vm_init and early console setup on K70U")
    mode.add_argument("--f03", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="trace K70U bootstrap mappings through the arm_vm_init call site")
    mode.add_argument("--f02", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                     help="trace two pre-MMU checkpoints on this lab device only")
    args = cli.parse_args()
    require(not args.output.resolve().is_relative_to(ROOT) and args.output.name.endswith(".offline.bin"),
            "use an external *.offline.bin")
    require(args.fd.name == "SILICIUM_UEFI-3e0d77d-release.fd", "use the matched board RELEASE FD")
    report = json.loads(args.kernel.with_suffix(".json").read_text("utf8"))
    verify(report, args.kernel)
    require(report["matcher_version"] == 14 and Path(report["output"]).resolve() == args.kernel.resolve(),
            "mismatched prelink report")
    kernel = args.kernel.read_bytes()
    config = CONFIG
    tag = next((t for t in TAGS[1:] if getattr(args, t.lower())), "F01")
    adt, trust = inputs(args.deps, args.dtb, args.manifest, xnu_handle=tag >= "F08",
                        match_os=tag >= "F20")
    if tag != "F01":
        if tag in ("F21", "F22", "F23"):
            from f21_trace import trace
        elif tag == "F02":
            from f02_trace import trace
        else:
            from f03_trace import trace
        native, zig = getattr(args, tag.lower())
        options = {"F04": {"vm": True}, "F05": {"boot": True}, "F06": {"io": True}}.get(tag, {})
        if "F07" <= tag <= "F20":
            options = {"dt": True, "dt_tag": tag}
        if tag in ("F22", "F23"):
            options = {"power": True, "refclk": tag == "F23"}
        kernel = trace(kernel, native.read_bytes(), zig, **options)
        config = CONFIG.replace(b"F01", tag.encode()).replace(b"timeout = 8", b"timeout = 2")
    if tag >= "F11":
        # The kernel __TEXT overlaps the fileset __PRELINK_TEXT. Keep
        # contiguous hint bits consistent from the first map to the last.
        config = config.replace(b'args = "-v"', b'args = "-v use_contiguous_hint=0"')
        require(tomllib.loads(config.decode())["entry"][0]["args"] == "-v use_contiguous_hint=0",
                "expected F11 kernel arguments")
    files = {"unixnu.toml": config, "Payloads/kernel.macho": kernel,
             "Payloads/kernel.macho.adt": adt, "Payloads/kernel.macho.trustcache": trust}
    with tempfile.TemporaryDirectory() as temp:
        disk = volume(Path(temp) / "fileset.fat", files)
        body = pack(args.images, args.shim.read_bytes(), args.fd.read_bytes(), disk, tag=tag)
    with args.output.open("xb") as f:
        f.write(body)
    print(f"{tag} body {len(body)}, LZ4 {struct.unpack_from('<I', body, 8)[0]}, "
          f"ADT {len(adt)}, trust caches {len(trust)}. No OS or Data volume.")


if __name__ == "__main__":
    main()
