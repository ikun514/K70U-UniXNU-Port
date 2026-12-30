#!/usr/bin/env python3
"""Build offline engineering fixtures with three local keys. No device operations."""
import argparse
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import tempfile

from boot_layout import CAPACITY, PAGE, boot_key, inspect, metadata, require

SOURCE = Path(__file__).resolve().parents[2]
ROLES = {"boot": 2048, "gki": 4096, "root": 4096}


def build(body, keys, avbtool, out):
    require(body.name.endswith(".offline.bin"), "expected a lab payload")
    for path in (keys, out, body):
        require(not path.resolve().is_relative_to(SOURCE), "keep local files outside Git")
    require(not out.resolve().is_relative_to(keys.resolve()), "separate output from keys")
    key = {role: (keys / (role + ".pem")).resolve(strict=True) for role in ROLES}
    require(all(p.parent == keys.resolve() for p in key.values()), "unexpected key location")
    payload = body.read_bytes()
    require(payload[:8] == b"ANDROID!" and len(payload) >= PAGE, "Android header")
    size, ramdisk, _, header = struct.unpack_from("<4I", payload, 8)
    require(header == 1584 and ramdisk == 0 and 0 < size
            and struct.unpack_from("<I", payload, 40)[0] == 4
            and struct.unpack_from("<I", payload, 1580)[0] == 0
            and len(payload) == PAGE + (size+PAGE-1)//PAGE*PAGE
            and not any(payload[PAGE+size:]), "unexpected v4 body")
    label = re.fullmatch(rb"k70u\.xnu=([0-9a-f]{6}):pending!", payload[44:68])
    if payload[44:PAGE] == b"k70u.uefi=68e275f:menu".ljust(PAGE-44, b"\0"):
        tag = "uefi-68e275f"
    elif payload[44:PAGE] == b"k70u.uefi=23052cf:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-23052cf-f44"
    elif payload[44:PAGE] == b"k70u.uefi=13bc5be:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-13bc5be-f44"
    elif payload[44:PAGE] == b"k70u.uefi=aa80428:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-aa80428-f44"
    elif payload[44:PAGE] == b"k70u.uefi=ae66897:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-ae66897-f44"
    elif payload[44:PAGE] == b"k70u.uefi=e759131:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-e759131-f44"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f44".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f44"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f43".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f43"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f42".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f42"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f41".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f41"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f40".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f40"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f39".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f39"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f38".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f38"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f37".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f37"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f36".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f36"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f35".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f35"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f26".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f26"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f25".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f25"
    elif payload[44:PAGE] == b"k70u.uefi=966c370:f24".ljust(PAGE-44, b"\0"):
        tag = "uefi-966c370-f24"
    elif payload[44:PAGE] in {f"k70u.uefi=3e0d77d:f{n:02d}".encode().ljust(PAGE-44, b"\0")
                               for n in range(1, 24)}:
        tag = "uefi-3e0d77d-" + payload[62:65].decode("ascii")
    else:
        require(label and not any(payload[68:PAGE]), "unrecognized lab image")
        tag = label[1].decode()

    def avb(role, operation, *args):
        subprocess.run([sys.executable, avbtool.resolve(), operation, "--key", key[role],
                        *args], check=True, cwd=work)

    def footer(role, name, path, *args):
        avb(role, "add_hash_footer", "--image", path, "--partition_name", name,
            "--algorithm", f"SHA256_RSA{ROLES[role]}", "--hash_algorithm", "sha256",
            "--salt", secrets.token_hex(32), *args)

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        public = {}
        for role in ROLES:
            pub = work / (role + ".avbpubkey")
            avb(role, "extract_public_key", "--output", pub)
            public[role] = pub.read_bytes()
        require(len(set(public.values())) == 3, "use three distinct lab keys")
        boot, kernel = work / "boot", work / "kernel"
        boot.write_bytes(payload)
        kernel.write_bytes(payload[PAGE:PAGE+size])
        certs = bytearray()
        for name, path in (("boot", boot), ("generic_kernel", kernel)):
            cert = work / (name + ".cert")
            footer("gki", name, path, "--dynamic_partition_size",
                   "--do_not_append_vbmeta_image", "--output_vbmeta_image", cert,
                   "--prop", "ARCH:arm64", "--prop", "BRANCH:android14-6.1",
                   "--prop", "KERNEL_RELEASE:6.1.162-android14-11-gddab21e1a7ae",
                   "--prop", "org.unixnu.rothko.lab:" + tag)
            data = cert.read_bytes()
            require(metadata(data)[0] == public["gki"], "GKI key field")
            certs.extend(data)
        require(len(certs) <= 16384, "certificate overflow")
        boot.write_bytes(payload + certs.ljust(16384, b"\0"))
        footer("boot", "boot", boot, "--partition_size", str(CAPACITY),
               "--prop", "org.unixnu.rothko.lab:" + tag)
        parent = work / "parent"
        avb("root", "make_vbmeta_image", "--algorithm", "SHA256_RSA4096",
            "--chain_partition", "boot:3:boot.avbpubkey", "--output", parent)
        image, chain = boot.read_bytes(), parent.read_bytes()
        require(metadata(chain)[0] == public["root"] and boot_key(chain) == public["boot"],
                "unexpected parent key fields")
        require(image[:len(payload)] == payload, "payload changed")
        layout = inspect(image, chain)
        out.mkdir(parents=True, exist_ok=False)
        (out / "boot.lab.bin").write_bytes(image)
        (out / "boot-parent.lab.bin").write_bytes(chain)
        print(f"{tag} body/offset/metadata {layout}, certificates {len(certs)}")
        print("Offline boot-only chain. No device trust or full OS. Do not flash.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("body", "keys", "avbtool", "out"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    build(args.body, args.keys, args.avbtool, args.out)
