"""Read back a local F44 12 GiB SMP image before the lab run. AVB is checked separately."""
import argparse
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import runpy
import struct
import tomllib

import lz4.block
from pyfatfs.PyFatFS import PyFatBytesIOFS

from fileset_volume import BASE, MIB, ROOT, SPAN_FIRMWARE, require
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


def check(image, window_mib, fd_sha256, cpus):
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
    with PyFatBytesIOFS(unpack_fat(memoryview(raw)[24*MIB:])) as fs:
        adt = fs.readbytes(BASE + "Payloads/kernel.macho.adt")
        config = tomllib.loads(fs.readbytes(BASE + "unixnu.toml").decode())
    args = config["entry"][0]["args"].split()
    for key, val in (("window-auto", 0), ("cpus", cpus), ("sheng-smp", 1)):
        require([a for a in args if a.startswith(key+"=")] == [f"{key}={val}"], key)
    read = runpy.run_path(str(ROOT / "scripts/check-iphone-adt.py"))["read_adt"]
    chosen = read(adt)["/device-tree/chosen"]
    for key, val in (("dram-base", 0x40000000), ("dram-size", 12 << 30),
                     ("darwinboot-memory-floor", 0x16c000000),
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
    args = parser.parse_args()
    print(check(args.image.read_bytes(), args.window_mib, args.fd_sha256, args.cpus))
