"""Read back a local F44 12 GiB SMP image before the lab run. AVB is checked separately."""
import argparse
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import lzma
import runpy
import struct
import tomllib
from uuid import UUID

import lz4.block
from pyfatfs.PyFatFS import PyFatBytesIOFS

from fileset_volume import BASE, MIB, ROOT, SPAN_FIRMWARE, require
from window_profiles import PROFILES
from sparse_fat import LOGICAL, PAGE, PREFIX, SLOT, START


def unpack_fat(data):
    require(len(data) == SLOT and struct.unpack_from("<8sII", data) ==
            (b"K70USP01", LOGICAL, PAGE), "wrong sparse FAT header")
    out = BytesIO()
    page = START
    for i in range(LOGICAL // PAGE):
        index, = struct.unpack_from("<H", data, 16 + 2*i)
        if index:
            require(index == page and page < SLOT // PAGE, "unexpected sparse FAT mapping")
            out.write(data[index*PAGE:(index+1)*PAGE])
            page += 1
        else:
            require(i >= PREFIX, "missing required FAT prefix")
            out.write(bytes(PAGE))
    out.seek(0)
    return out


def check_publishers(fd, window_mib):
    """Check the two linked FFS drivers, independent of the build label."""
    # Board RELEASE layout, LZMA GUID-defined section with no vendor header.
    marker = UUID("ee4e5898-3914-4259-9d6e-dc7bd79403cf").bytes_le + b"\x18\0\1\0"
    at = fd.find(marker)
    require(at >= 4 and fd[at-1] == 2 and fd.count(marker) == 1, "expected one LZMA section")
    end = at - 4 + int.from_bytes(fd[at-4:at-1], "little")
    require(at+20 < end <= len(fd), "bad compressed section extent")
    stream = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=64*MIB)
    fv = stream.decompress(fd[at+20:end], max_length=16*MIB)
    require(stream.eof and not stream.unused_data, "invalid firmware volume")
    protocol = PROFILES[window_mib].protocol
    require(protocol is not None, "no publisher check for this profile")
    interface = UUID(protocol + "-3c38-4179-a285-ab25d64abe50").bytes_le
    for name, guid, token in (
        ("RothkoRamDiskDxe", "27b5f6fd-07f9-4ed1-8738-57762e02c283", b"mblock_info"),
        ("DarwinBoot", "1b64af87-8415-4b57-9b16-680d70913b9f", b"rothko-map"),
    ):
        # The same GUID can also occur in the firmware volume's APRIORI file.
        key = UUID(guid).bytes_le
        matches = [i for i in range(0, len(fv)-24, 8) if fv[i:i+16] == key and fv[i+18] == 7]
        require(len(matches) == 1, f"expected one {name} driver")
        pos, = matches
        size = int.from_bytes(fv[pos+20:pos+23], "little")
        require(24 < size < 0xffffff and pos+size <= len(fv), f"bad {name} extent")
        driver = fv[pos+24:pos+size]
        require(interface in driver and token in driver, f"stale or mismatched {name}")


def check_metal_fileset(kernel, cache, addon, bundle_dir):
    """Compare the final FAT files with the separately provisioned plugin."""
    owner = runpy.run_path(str(ROOT / "kits/rothko/ssh/package.py"))
    owner["check_metal_source"](kernel)
    identity = owner["verify_metal_bundle"](bundle_dir)
    expected = owner["validate"](addon, with_mali=True, with_metal=True)
    require(len(expected) == len(set(expected)) == 6 and expected[-1] == identity,
            "unexpected Metal owner set")
    require(addon in kernel and all(marker in kernel for marker in
            (b"MTLPLUG\0", b"MTLMNT\0", b"/usr/libexec/metal_surface\0")),
            "Metal addon or publication markers missing")
    require(len(cache) >= 20, "truncated trust cache")
    count, a, b, c, d = struct.unpack_from("<5I", cache)
    require(count == 4 and 20 <= a < b < c < d and len(cache) - d == 24 + 24 * len(expected),
            "unexpected owner module extent")
    version, _, entries = struct.unpack_from("<I16sI", cache, d)
    require(version == 2 and entries == len(expected), "unexpected owner module header")
    # The pinned builder emits SHA-256 records with three zero flags.
    actual = [cache[pos:pos+24] for pos in range(d+24, len(cache), 24)]
    records = [bytes.fromhex(digest) + bytes((2, 0, 0, 0)) for digest in expected]
    require(sorted(actual) == sorted(records), "Metal owner module differs")


def check(image, window_mib, fd_sha256, cpus, *, lab_ssh=None, metal_bundle=None):
    require((lab_ssh is None) == (metal_bundle is None), "supply both --lab-ssh and --metal-bundle")
    version = SPAN_FIRMWARE[window_mib]
    label = f"k70u.uefi={version}:f44".encode()
    require(image[:8] == b"ANDROID!" and image[44:PAGE] == label.ljust(PAGE-44, b"\0"),
            "firmware label does not match window")
    end = PAGE + struct.unpack_from("<I", image, 8)[0]
    magic = runpy.run_path(str(ROOT / "scripts/build-uefi-lab.py"))["MAGIC"]
    require(end <= len(image) and image[PAGE:PAGE+4] == magic, "bad payload")
    pos = PAGE + 4
    raw = bytearray()
    for _ in range(15):
        require(pos+4 <= end, "missing LZ4 extent")
        size, = struct.unpack_from("<I", image, pos)
        pos += 4
        require(0 < size <= end-pos, "truncated LZ4 extent")
        block = lz4.block.decompress(image[pos:pos+size], uncompressed_size=8*MIB)
        require(len(block) == 8*MIB, "unexpected decoded length")
        raw.extend(block)
        pos += size
    require(pos == end, "trailing payload")
    require(sha256(raw[PAGE:PAGE+2*MIB]).hexdigest() == fd_sha256.lower(),
            "embedded firmware does not match the RELEASE build")
    if PROFILES[window_mib].protocol:
        check_publishers(raw[PAGE:PAGE+2*MIB], window_mib)
    with PyFatBytesIOFS(unpack_fat(memoryview(raw)[24*MIB:])) as fs:
        if metal_bundle is not None:
            check_metal_fileset(fs.readbytes(BASE + "Payloads/kernel.macho"),
                                fs.readbytes(BASE + "Payloads/kernel.macho.trustcache"),
                                lab_ssh.read_bytes(), metal_bundle)
        adt = fs.readbytes(BASE + "Payloads/kernel.macho.adt")
        config = tomllib.loads(fs.readbytes(BASE + "unixnu.toml").decode())
    args = config["entry"][0]["args"].split()
    for key, val in (("window-auto", 0), ("cpus", cpus), ("sheng-smp", 1)):
        require([a for a in args if a.startswith(key+"=")] == [f"{key}={val}"], key)
    read = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    chosen = read(adt)["/device-tree/chosen"]
    for key, val in (("dram-base", 0x40000000), ("dram-size", 12 << 30),
                     ("darwinboot-memory-floor", PROFILES[window_mib].floor),
                     ("darwinboot-memory-size", window_mib*MIB)):
        require(chosen[key] == struct.pack("<Q", val), key)
    require(chosen["darwinboot-memory-excluded"] == bytes(48)
            and chosen["rothko-map"] == bytes(40), "unexpected pre-filled EFI report")
    return f"FD {version} matched, ADT 12 GiB, window {window_mib} MiB, CPUs {cpus}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--window-mib", type=int, required=True, choices=tuple(SPAN_FIRMWARE))
    parser.add_argument("--fd-sha256", required=True, help="digest from the independent RELEASE build")
    parser.add_argument("--cpus", type=int, choices=(2, 4, 8), required=True)
    parser.add_argument("--lab-ssh", type=Path, help="private eight-file addon for Metal verification")
    parser.add_argument("--metal-bundle", type=Path, help="matching external signed plugin directory")
    args = parser.parse_args()
    print(check(args.image.read_bytes(), args.window_mib, args.fd_sha256, args.cpus,
                lab_ssh=args.lab_ssh, metal_bundle=args.metal_bundle))
    if args.metal_bundle is not None:
        print("Verified Metal addon, six owner identities and external bundle")
