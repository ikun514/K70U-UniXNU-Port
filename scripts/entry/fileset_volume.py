#!/usr/bin/env python3
"""Build a K70U 120 MiB extended Image with a read-only DarwinBoot fileset volume."""
import argparse
from window_profiles import PROFILES
import hashlib
import json
from pathlib import Path
import plistlib
import runpy
import struct
import sys
import tempfile
import tomllib
import uuid

import lz4.block
from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS

from strict_fileset import git, require, verify

ROOT = Path(__file__).resolve().parents[2]
MIB = 1 << 20
BASE = "/EFI/UniXNU/"
TAGS = tuple(f"F{n:02d}" for n in range(1, 27)) + ("F35", "F36", "F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44")
SPARSE_TAGS = ("F24", "F25", "F26", "F35", "F36", "F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44")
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


def app_disk(manifest):
    info = plistlib.loads(manifest.read_bytes())
    ids = [i for i in info["BuildIdentities"] if i["Info"]["DeviceClass"] == "v54ap"
           and i["Info"]["Variant"] == "Customer Erase Install (IPSW)"]
    require(len(ids) == 1 and info["ProductBuildVersion"] == "24B156", "AppOS identity")
    name = ids[0]["Manifest"]["Cryptex1,AppOS"]["Info"]["Path"]
    require(name == "141-08824-252.dmg", "AppOS member")
    path = manifest.parent / name
    require(path.stat().st_size == 16*MIB, "expected full AppOS")
    data = path.read_bytes()
    require(struct.unpack_from("<4sIQ", data, 32) == (b"NXSB", 4096, 4096) and
            data[72:88] == bytes.fromhex("9c3669b56de743ac8b4a034966b4e557"), "AppOS container")
    return data


SPAN_MIB = 2560
SPAN_FD = PROFILES[SPAN_MIB].fd
SPAN_FIRMWARE = {size: profile.fd for size, profile in PROFILES.items()}
WINDOW_MIB = (384, 512, *SPAN_FIRMWARE)


def add_ram_layout(adt, layout, window_mib=None):
    """Keep the locally exported startup metadata in the signed handoff only."""
    from unixnu.devicetree import node
    read = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    raw = layout.read_bytes()
    # Pin the exact list of paths, permissions and owners produced from 24B156.
    digest = hashlib.sha256(raw).hexdigest()
    full = digest == "0812ccff8bf5a2ae26a2cb76666a3673299a17b3ef854269ff4dbb097afac5a1"
    require(not full or window_mib in SPAN_FIRMWARE, "full layout requires a matched high window")
    if not full and digest != "c7bb8f3cd38ffbf9d75f52eb3c2435b6d35381cc6b952401fa6f51078ea7d59c":
        raise ValueError("unexpected 24B156 startup metadata")
    rows = json.loads(raw)
    for name in ("keybags", "containers", "containers/Bundle", "containers/Data",
                 "containers/Data/System", "containers/Shared", "containers/Shared/SystemGroup",
                 "containers/Temp"):
        rows.append((name, 0, 0, 0o755))
    rows.append(("mobile/tmp", 501, 501, 0o700))
    data = bytearray((b"VAR2" if full else b"VAR1") + struct.pack("<I", len(rows)))
    for name, uid, gid, mode in rows:
        path = name.encode("ascii")
        if full:
            require(0 < len(path) < 192, "full RAM directory length")
            data.extend(struct.pack("<HHHH", uid, gid, mode, len(path)) + path)
        else:
            require(0 < len(path) < 48, "RAM directory length")
            data.extend(struct.pack("<HHH48s", uid, gid, mode, path))
    nodes = read(adt)
    chosen = nodes["/device-tree/chosen"]
    props = [(k, v) for k, v in chosen.items() if k != "name"]
    original = node("chosen", props)
    start = adt.find(original[8:])
    require(start >= 8 and adt.count(original[8:]) == 1 and "rothko-var" not in chosen,
            "unexpected chosen node")
    count = struct.unpack_from("<I", adt, start-8)[0]
    require(count == len(chosen), "chosen property count")
    extra = [("rothko-var", bytes(data))]
    if window_mib is not None:
        require(window_mib in WINDOW_MIB and not any(k.startswith("darwinboot-") for k in chosen),
                "expected the unmodified F44 handoff")
        extra.append(("darwinboot-memory-size", struct.pack("<Q", window_mib * MIB)))
        if window_mib in SPAN_FIRMWARE:
            # Match owned_memory_excluded_ranges=3. Only DarwinBoot writes
            # physical exclusions, using the final ExitBootServices map.
            extra.extend([("darwinboot-memory-floor", struct.pack("<Q", PROFILES[window_mib].floor)),
                          ("darwinboot-memory-excluded", bytes(3 * 16)),
                          ("rothko-map", bytes(40))])
    chosen.update(extra)
    new = node("chosen", [*props, *extra])
    result = new[:4] + adt[start-4:start] + new[8:]
    result = adt[:start-8] + result + adt[start+len(original)-8:]
    require(len(result) <= (0x8000 if full else 0x4000) and read(result) == nodes, "unexpected ADT change")
    return result


def lab_dram_12g(adt, window_mib=SPAN_MIB):
    """Describe the measured board DRAM, without enlarging DarwinBoot's owned window."""
    read = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    nodes = read(adt)
    chosen = nodes["/device-tree/chosen"]
    require(window_mib in SPAN_FIRMWARE, "unknown 12 GiB high window")
    require(chosen.get("dram-base") == struct.pack("<Q", 0x40000000)
            and chosen.get("dram-size") == struct.pack("<Q", 0x1c0000000)
            and chosen.get("darwinboot-memory-size") == struct.pack("<Q", window_mib * MIB)
            and chosen.get("darwinboot-memory-floor") == struct.pack("<Q", PROFILES[window_mib].floor)
            and chosen.get("darwinboot-memory-excluded") == bytes(3 * 16),
            "expected a matching unmodified high-window handoff")
    key = struct.pack("<32sI", b"dram-size", 8)
    old = key + chosen["dram-size"]
    require(adt.count(old) == 1, "ambiguous DRAM property")
    chosen["dram-size"] = struct.pack("<Q", 12 << 30)
    result = adt.replace(old, key + chosen["dram-size"], 1)
    require(len(result) == len(adt) and read(result) == nodes, "unexpected ADT mutation")
    return result


def inputs(deps, dtb, manifest, *, xnu_handle=False, match_os=False, ramdisk=False):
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
    # F20 and later keep the OS selector independent of any test medium.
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
    adt = generate(dtb, config, unique_chip_id=helper["TEST_ID"], data=ramdisk, trust=True)
    if xnu_handle:
        adt = helper["gic_handle"](adt)
    helper["verify"](read_fdt(dtb.read_bytes()), adt, trust=True, root_uuid=root_uuid, ramdisk=ramdisk)
    return adt, caches(manifest, im4p_payload)


def volume(path, files, *, sparse=False):
    size = (112 if sparse else 96)*MIB
    require(sum(map(len, files.values())) < size - 2*MIB, "fileset exceeds FAT32 budget")
    with path.open("xb") as f:
        f.truncate(size)
    fat = PyFat()
    fat.mkfs(str(path), PyFat.FAT_TYPE_FAT32, size=size, label="K70UTEST")
    fat.close()
    with PyFatFS(str(path)) as fs:
        fs.makedirs(BASE + "Payloads")
        for name, data in files.items():
            fs.writebytes(BASE + name, data)
    with PyFatFS(str(path), read_only=True) as fs:
        for name, data in files.items():
            require(fs.getsize(BASE + name) == len(data), "bad volume entry " + name)
    raw = path.read_bytes()
    require(len(raw) == size and raw[71:90] == b"K70UTEST   FAT32   " and raw[13] == 1,
            "unexpected FAT32 geometry")
    if sparse:
        from sparse_fat import pack_sparse
        return pack_sparse(raw)
    return raw


def pack(images, shim, fd, disk, *, tag="F01", span=False, window_mib=SPAN_MIB):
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
    version = "966c370" if tag in SPARSE_TAGS else "3e0d77d"
    if span:
        require(tag == "F44", "span requires the F44 payload")
        require(window_mib in SPAN_FIRMWARE, "unmatched high window")
        version = SPAN_FIRMWARE[window_mib]
    require((disk[:8] == b"K70USP01") == (tag in SPARSE_TAGS), "FAT encoding mismatch")
    token = f"k70u.uefi={version}:{tag.lower()}".encode()
    header[44:44+len(token)] = token
    struct.pack_into("<I", header, 8, len(payload))
    body = header + payload + bytes(-len(payload) % 4096)
    require(len(body) + 16384 + 69632 <= 64*MIB, "no room for GKI and boot metadata")
    return body


DEDICATED_MARKER = b"K70U-VAR-3/unixnu_data/512/262144/24B156\0"


def check_data_kernel(tag, kernel):
    """Legacy kernels carry a seed. The dedicated driver only reopens external APFS."""
    require(tag == "F44" and b"rothko-var\0" in kernel, "expected F44 Data directory reader")
    if DEDICATED_MARKER in kernel:
        require(uuid.UUID("7ad6bd15-57cf-4a67-8800-8386fe888123").bytes in kernel and
                b"VDMIR!" in kernel and b"RAMDIR2\0" in kernel and
                b"K70U-VAR-1/" not in kernel and b"K70U-VAR-2/" not in kernel,
                "expected dedicated Data container and GPT mirror guards")
    else:
        require(b"K70U-VAR-3/" not in kernel and
                uuid.UUID("11d026ae-d2ce-41fb-bdc3-61ad7a156e55").bytes in kernel,
                "expected embedded RAM Data seed")


def app_arguments(args, kernel, tag, cores):
    """Select the sealed OS view independently of Data's one-time copy."""
    smp = ""
    dedicated = DEDICATED_MARKER in kernel
    persistent4 = b"K70U-VAR-2/16384/4096/24B156\0" in kernel
    coupled = args.lab_full_apps and args.lab_app_view
    if dedicated or coupled:
        require(b"rothko-full-view\0" in kernel and (dedicated or persistent4) and
                (args.lab_app_view or args.lab_full_apps) and b"K70U-VAR-1/" not in kernel and
                not (dedicated and b"K70U-VAR-2/" in kernel),
                "full view or dedicated Data needs 0070 and one persistent layout")
    if args.lab_ca_sync:
        require(tag == "F44" and cores == 8 and (args.lab_full_apps or args.lab_app_view) and args.lab_ssh and
                b"K70U-F44:RESIDE" in kernel and (persistent4 or dedicated) and
                all(key in kernel for key in (b"rothko-ca-sync\0", b"CASYNC\0", b"CA_DISABLE_ASYNCHRONOUS=1\0")),
                "CA sync requires a resident full-size owner build with the 24B156 render policy")
        smp += " rothko-ca-sync=1"
    if args.lab_app_view:
        require(tag == "F44" and cores == 8 and args.ram_var and args.lab_ssh and
                args.lab_dram_12g and args.window_mib == 7744 and not args.lab_staged_apps and
                not args.lab_app_migration, "OS app view requires the exclusive 7744 MiB owner lab profile")
        require(all(s in kernel for s in (b"rothko-view\0", b"APPVIEW\0", b"APPLIVE\0")),
                "missing the 24B156 read-only app view or probes")
        smp += " rothko-view=1"
    repeat = getattr(args, "lab_ls_refresh", False)
    if args.lab_ls_rebuild or args.lab_ls_v2 or repeat:
        require(sum((args.lab_ls_rebuild, args.lab_ls_v2, repeat)) == 1, "choose one LaunchServices cache generation")
        require(args.lab_app_view and not args.lab_full_apps and b"rothko-ls\0" in kernel and b"APPLS\0" in kernel,
                "cache rebuild needs a separate app-view boot without staging")
        if repeat:
            require(dedicated and args.lab_ca_sync and b"/private/var/db/.rothko-24B156-ls-last\0" in kernel,
                    "repeat recovery needs 0071 on dedicated Data with CA sync")
        saved = b"ls-v2" if args.lab_ls_v2 or repeat else b"ls-v1"
        require(b"/private/var/db/.rothko-24B156-" + saved + b"\0" in kernel,
                "missing retained LaunchServices cache path for selected generation")
        smp += " rothko-ls=3" if repeat else " rothko-ls=2" if args.lab_ls_v2 else " rothko-ls=1"
    ram_full = b"K70U-F44:RAM4G!\n" in kernel
    if ram_full:
        require(args.lab_full_apps and b"K70U-VAR-" not in kernel and b"K70U-F44:RESIDE" not in kernel,
                "sparse 4 GiB rehearsal requires full staging without a persistent store or resident mode")
    if args.lab_full_apps:
        require(not (args.lab_staged_apps or args.lab_app_migration) and
                (ram_full or dedicated or persistent4) and b"APPSTEP\0" in kernel,
                "full staging needs 4 GiB or dedicated Data without a migration override")
    if args.lab_staged_apps or args.lab_full_apps:
        require(tag == "F44" and cores == 8 and args.ram_var and args.lab_ssh and
                args.lab_dram_12g and args.window_mib == 7744, "staging requires the 7744 MiB owner lab profile")
        require(all(s in kernel for s in (b"rothko-apps\0", b"APPSEED\0", b"APPFILES\0")),
                "missing the 24B156 staged-app copier or probes")
        if args.lab_staged_apps:
            require(b"K70U-VAR-1/17409/2048/24B156\0" in kernel, "five apps require legacy Data")
        if coupled:
            smp += " rothko-full-view=2"
        else:
            smp += " rothko-apps=2" if args.lab_full_apps else " rothko-apps=1"
    if args.lab_app_migration:
        require(args.lab_staged_apps and b"rothko-migrate\0" in kernel and b"APPMIG\0" in kernel,
                "migration needs --lab-staged-apps and the matching kernel")
        smp += " rothko-migrate=1"
    return smp


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--lab-ssh", type=Path, help="same owner addon used for the USB SSH kernel")
    cli.add_argument("--lab-ca-sync", action="store_true",
                     help="request synchronous QuartzCore rendering in the 24B156 lab backboardd")
    cli.add_argument("--lab-full-apps", action="store_true",
                     help="stage the complete sealed 24B156 tree on a supported Data volume")
    cli.add_argument("--lab-staged-apps", action="store_true",
                     help="stage the five selected 24B156 system apps on persistent lab Data")
    cli.add_argument("--lab-ls-rebuild", action="store_true",
                     help="retain the 10108928 B lab LaunchServices cache as ls-v1 and request one rebuild")
    cli.add_argument("--lab-ls-refresh", action="store_true",
                     help="on first selected 256 GiB B boot, rotate one known degraded user cache after v2 recovery")
    cli.add_argument("--lab-ls-v2", action="store_true",
                     help="retain the 10158080 B lab LaunchServices cache as ls-v2 and request one rebuild without /Applications nobrowse")
    cli.add_argument("--lab-app-view", action="store_true",
                     help="mount the original read-only staged OS apps over /Applications")
    cli.add_argument("--lab-app-migration", action="store_true",
                     help="request one native migration on previously staged F46cj Data")
    for arg in ("deps", "dtb", "manifest", "kernel", "images", "shim", "fd", "output"):
        cli.add_argument(arg, type=Path)
    cli.add_argument("--ram-var", type=Path, metavar="LAYOUT", help="local var_input.py --layout for RAM Data")
    cli.add_argument("--display-node", action="store_true",
                     help="describe the Rothko internal display in the F44v timed handoff")
    smp_mode = cli.add_mutually_exclusive_group()
    smp_mode.add_argument("--cpus", type=int, choices=(2, 4, 8), help="F46 lab CPU count")
    smp_mode.add_argument("--dual-core", action="store_true",
                          help="limit the F46 high-window pilot to CPU 0 and CPU 1 with PSCI and SGI")
    cli.add_argument("--lab-dram-12g", action="store_true",
                     help="use the measured 12 GiB DRAM extent for the F46 SMP lab window")
    cli.add_argument("--window-mib", type=int, choices=WINDOW_MIB,
                     help="384/512 contiguous or 2560/2816/4160/6208/7744 with the 12 GiB board span firmware")
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--f44", action="store_true",
                      help="F44 owner-trusted media with PID 1 cache and syscall diagnostics")
    mode.add_argument("--f43", action="store_true",
                      help="F43 verified storage with owner root trust and SystemOS union")
    mode.add_argument("--f42", action="store_true",
                      help="F42 verified storage with audit only")
    mode.add_argument("--f41", action="store_true",
                      help="F41 diagnostic wake points before policy loading")
    mode.add_argument("--f40", action="store_true",
                      help="F40 signed media with cooperative OS service sampling")
    mode.add_argument("--f39", action="store_true",
                      help="F39 verified media with synchronous OS provider matching")
    mode.add_argument("--f38", action="store_true",
                      help="pre-publication probes and first IOStorage callback tracing")
    mode.add_argument("--f37", action="store_true",
                      help="timed signed UFS reads after HS-G1 negotiation")
    mode.add_argument("--f36", action="store_true",
                      help="signed UFS read-only media with independent APFS diagnostics")
    mode.add_argument("--f35", action="store_true",
                      help="read-only OS and SystemOS with root and PID 1 diagnostics")
    mode.add_argument("--f26", action="store_true",
                      help="use the source-built read-only AppOS provider with native diagnostics")
    mode.add_argument("--f25", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="observe selected IOStorageFamily and APFS classes with the F24 input")
    mode.add_argument("--f24", nargs=2, type=Path, metavar=("NATIVE", "ZIG"),
                      help="pass 24B156 AppOS as a non-root memory device with sparse FAT firmware")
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
    tag = next((t for t in TAGS[1:] if getattr(args, t.lower())), "F01")
    version = "966c370" if tag in SPARSE_TAGS else "3e0d77d"
    span = args.window_mib in SPAN_FIRMWARE
    if span and args.window_mib != SPAN_MIB:
        require(args.lab_dram_12g, f"{args.window_mib} MiB needs the full 12 GiB DRAM description")
    cores = 2 if args.dual_core else args.cpus
    if args.lab_dram_12g:
        require(cores, "12 GiB lab description requires the SMP profile")
    if cores:
        require(span and tag == "F44" and args.ram_var, "SMP requires the F46 handoff")
        require(cores == 2 or args.lab_dram_12g, "4/8 cores require the measured 12 GiB extent")
    if span:
        version = SPAN_FIRMWARE[args.window_mib]
    require(args.fd.name == f"SILICIUM_UEFI-{version}-release.fd", "use the matched board RELEASE FD")
    report = json.loads(args.kernel.with_suffix(".json").read_text("utf8"))
    verify(report, args.kernel)
    require(report["matcher_version"] == 14 and Path(report["output"]).resolve() == args.kernel.resolve(),
            "mismatched prelink report")
    kernel = args.kernel.read_bytes()
    if span:
        require(all(marker in kernel for marker in
                    (b"darwinboot-memory-excluded\0", b"EFIRUN\0", b"EFISPAN\0", b"EFIHOLE\0")),
                "span requires the exclusion-aware XNU and map observer")
    config = CONFIG
    adt, trust = inputs(args.deps, args.dtb, args.manifest, xnu_handle=tag >= "F08",
                        match_os=tag >= "F20", ramdisk=tag in SPARSE_TAGS)
    if args.window_mib is not None:
        require(tag == "F44" and args.ram_var, "--window-mib requires --f44 --ram-var")
    if args.ram_var:
        check_data_kernel(tag, kernel)
        adt = add_ram_layout(adt, args.ram_var, args.window_mib)
        if args.lab_dram_12g:
            adt = lab_dram_12g(adt, args.window_mib)
        require((len(adt) > 0x4000) == (b"RAMDIR2\0" in kernel),
                "mismatched RAM Data directory format")
    if args.display_node:
        require(tag == "F44" and args.ram_var and args.window_mib == 384 and
                all(marker in kernel for marker in (b"FRAMEPATH\0", b"APPTRAP\0", b"IOPATH\0",
                                                    b"IOCHILD\0", b"IOPROP\0", b"F44:R0:")),
                "Expected the F44v panel and discovery trace with timed RAM Data")
        adt = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["display_node"](adt)
    if tag in ("F35", "F36", "F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44"):
        if tag in ("F42", "F43", "F44"):
            for marker in (f"K70U-{tag}:VRFREE\n".encode(), f"K70U-{tag}:OSR001\n".encode(), b"BIND\0", b"POLICY\0"):
                require(marker in kernel, "missing audit or page index")
            if tag in ("F43", "F44"):
                for marker in (b"SYS_MOUNT_OK\0", b"DYLD_FLAGS_8\0", b"ACCEPT\0"):
                    require(marker in kernel, f"missing {tag} marker {marker!r}")
            require(not any(f"K70U-{tag}:".encode() + name in kernel for name in
                            (b"OSSYNC", b"VRYLD!", b"PREYLD", b"OASYNC")), "unexpected diagnostic variant")
        if tag == "F44":
            for marker in (b"K70U-F44:SYS08K\n", b"K70U-F44:SYS32K\n", b"CACHE\0", b"REGION\0",
                           b"LOOKUP\0", b"PROGRESS\0", b"REASON\0", b"K70PAN\0", b"FAIL\0", b"BREAK\0"):
                require(marker in kernel, f"missing F44 marker {marker!r}")
        if tag == "F39":
            require(b"K70U-F39:OSSYNC\n" in kernel, "missing sync marker")
        if tag == "F41":
            for name in ("PREYLD", "PREWAK", "G1YLD!", "G1WAKE", "MEMYLD", "MEMWAK"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, "missing wake probe " + name)
            require(b"K70PAN\0" in kernel and b"K70DAT\0" in kernel, "missing panic probes")
        if tag in ("F40", "F41"):
            for name in ("VRYLD!", "VRWAKE", "OASYNC", "YIELD!", "AWAKE!", "SMPEND"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, "missing sampler " + name)
        if tag in ("F39", "F40", "F41"):
            for name in ("OSBACK", "OSPUB!", "OSMAT!", "CLIENT", "NOCLNT"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, "missing service probe " + name)
        if tag in ("F38", "F39", "F40", "F41", "F42", "F43", "F44"):
            for name in ("OSPROB", "SYPROB", "OSPASS", "SYPASS", "OSCALL", "SYCALL"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, "missing media probe " + name)
        if tag in ("F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44"):
            for name in ("G1REQ!", "G1FAIL", "G1GOOD"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, "missing G1 marker " + name)
        if tag in ("F36", "F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44"):
            for name in ("VRLOAD", "VRREAD", "VRFAIL", "VROK!!"):
                require(f"K70U-{tag}:{name}\n".encode() in kernel, f"missing {tag} marker " + name)
        for name in ("UFSIN!", "APPHDR", "CLASOK", "GPTOK!", "MANOK!", "CNTOK!",
                     "OSSUB!", "SYSSUB", "OSUUID", "SYSUUI"):
            require(f"K70U-{tag}:{name}\n".encode() in kernel, f"missing {tag} marker " + name)
        require(b"ROOTAUTH_RO_ALLOW" not in kernel and
                b"rootvp not authenticated after mounting" in kernel, "unexpected root policy")
        for name in (b"AUTH", b"ACCEPT", b"SWITCH", b"FAULT", b"RETURN"):
            require(name + b"\0" in kernel, f"missing {tag} event " + name.decode())
    elif tag == "F26":
        # Source instrumentation only. F25 trace addresses do not apply to this build.
        for name in ("RAMIN!", "APPHDR", "BASEOK", "CLASOK", "WHOLER", "READOK", "APPUUI"):
            require(f"K70U-F26:{name}\n".encode() in kernel, "missing F26 marker " + name)
        require(b"RothkoBlockBase\0" in kernel and b"RothkoRamMedia\0" in kernel,
                "missing F26 storage classes")
    elif tag != "F01":
        if tag in ("F21", "F22", "F23"):
            from f21_trace import trace
        elif tag == "F02":
            from f02_trace import trace
        else:
            from f03_trace import trace
        native, zig = getattr(args, tag.lower())
        options = {"F04": {"vm": True}, "F05": {"boot": True}, "F06": {"io": True}}.get(tag, {})
        if "F07" <= tag <= "F20" or tag in ("F24", "F25"):
            options = {"dt": True, "dt_tag": tag}
        if tag in ("F22", "F23"):
            options = {"power": True, "refclk": tag == "F23"}
        kernel = trace(kernel, native.read_bytes(), zig, **options)
    if tag != "F01":
        config = CONFIG.replace(b"F01", tag.encode()).replace(b"timeout = 8", b"timeout = 2")
    if tag >= "F11":
        # The kernel __TEXT overlaps the fileset __PRELINK_TEXT. Keep
        # contiguous hint bits consistent from the first map to the last.
        config = config.replace(b'args = "-v"', b'args = "-v use_contiguous_hint=0"')
        require(tomllib.loads(config.decode())["entry"][0]["args"] == "-v use_contiguous_hint=0",
                "expected F11 kernel arguments")
    if span:
        config = config.replace(b'use_contiguous_hint=0"', b'use_contiguous_hint=0 window-auto=0"')
        require(tomllib.loads(config.decode())["entry"][0]["args"].endswith(" window-auto=0"),
                "expected fixed span")
    smp = f" cpus={cores} sheng-smp=1 armcpu-self-ipi=1 rothko-regboot=1" if cores else ""
    smp += app_arguments(args, kernel, tag, cores)
    if smp:
        require(b"rothko-regboot\0" in kernel and b"RAMDIR2\0" in kernel, "missing SMP handoff")
        slots = b"SMPCORE\0" in kernel and b"SMPHAND\0" in kernel
        legacy = cores == 2 and all(marker in kernel for marker in
                                    (b"SMPSTEP\0", b"SMPIRQ\0", b"SMPBOOT\0", b"SMPRESET\0"))
        require(slots or legacy, "missing per-core startup probes")
        config = config.replace(b'window-auto=0"', b'window-auto=0' + smp.encode() + b'"')
        require(tomllib.loads(config.decode())["entry"][0]["args"].endswith(smp),
                "CPU arguments missing from final handoff")
    if args.lab_ssh:
        addon = args.lab_ssh.read_bytes()
        require(tag == "F44" and args.ram_var and b"SSHLOAD\0" in kernel and addon in kernel,
                "USB owner package and kernel differ")
        owner = runpy.run_path(str(ROOT / "kits/rothko/ssh/package.py"))
        count = int.from_bytes(addon[8:12], "little")
        with_metal = (count == 8 and b"MTLPLUG\0" in kernel and b"MTLMNT\0" in kernel
                      and b"/usr/libexec/metal_surface\0" in kernel)
        with_mali = (count in (7, 8) and b"MLIVE" in kernel and b"RothkoMaliCsf" in kernel
                     and b"/usr/libexec/rothko-mali-smoke\0" in kernel)
        if with_metal:
            owner["check_metal_source"](kernel)
        with_over = count == 7 and not with_mali
        if with_over:
            require(b"RothkoOverService\0" in kernel and b"RothkoOverClient\0" in kernel,
                    "owner GPU diagnostic requires the dedicated client kernel")
        trust = owner["extend_trust"](args.deps / "core", trust, addon,
                                      with_over=with_over, with_mali=with_mali, with_metal=with_metal)
    else:
        require(b"SSHLOAD\0" not in kernel, "USB owner kernel needs its matching --lab-ssh addon")
    files = {"unixnu.toml": config, "Payloads/kernel.macho": kernel,
             "Payloads/kernel.macho.adt": adt, "Payloads/kernel.macho.trustcache": trust}
    if tag in SPARSE_TAGS:
        # DarwinBoot PlaceImage aligns kernel end, arguments and ADT to 16 KiB.
        # The F24 mdevadd observer checks this displacement against its own PC.
        from f02_trace import PAD
        end = 0
        offset = 32
        for _ in range(struct.unpack_from("<I", kernel, 16)[0]):
            command, size = struct.unpack_from("<II", kernel, offset)
            if command == 25:
                start, length = struct.unpack_from("<QQ", kernel, offset + 24)
                end = max(end, start + length)
            offset += size
        ramdisk = ((end - 0xfffffff007004000 + 0x3fff) & ~0x3fff) + 0x4000 + ((len(adt) + 0x3fff) & ~0x3fff)
        require(0 < len(adt) <= (0x8000 if span else 0x4000), "unexpected ADT size")
        if tag in ("F26", "F35", "F36", "F37", "F38", "F39", "F40", "F41", "F42", "F43", "F44"):
            require(len(kernel) <= ramdisk and ramdisk + 16 * MIB + 0x4000 <= 256 * MIB,
                    f"{tag} kernel and AppOS exceed placement window")
        else:
            require(ramdisk - (PAD & ~4095) == 0x1b55000, "RAMDisk layout mismatch")
        files["Payloads/AppOS.img"] = app_disk(args.manifest)
        files["unixnu.toml"] = config.replace(b'args = ', b'initrd = "Payloads/AppOS.img"\nargs = ')
        selected = tomllib.loads(files["unixnu.toml"].decode())["entry"][0]
        require(selected["initrd"] == "Payloads/AppOS.img" and
                selected["args"] == "-v use_contiguous_hint=0" + (" window-auto=0" if span else "") + smp,
                "non-root AppOS handoff")
    with tempfile.TemporaryDirectory() as temp:
        disk = volume(Path(temp) / "fileset.fat", files, sparse=tag in SPARSE_TAGS)
        body = pack(args.images, args.shim.read_bytes(), args.fd.read_bytes(), disk, tag=tag, span=span, window_mib=args.window_mib)
    with args.output.open("xb") as f:
        f.write(body)
    print(f"{tag} body {len(body)}, LZ4 {struct.unpack_from('<I', body, 8)[0]}, "
          f"ADT {len(adt)}, trust caches {len(trust)}. " +
          ("Data layout supplied. Storage backend selected at kernel build." if args.ram_var else "No OS or Data volume."))


if __name__ == "__main__":
    main()
