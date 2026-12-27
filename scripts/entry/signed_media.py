#!/usr/bin/env python3
"""Prepare an independent integrity policy for K70U read-only UFS media.

This does not establish Apple provenance or change APFS authentication.
Only process known 24B156 lab images. Keep the signing key outside Git.
"""
import argparse
from pathlib import Path
import runpy
import shutil
import struct
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[2]
MEDIA = (
    ("OS", "141-10103-223.dmg", 10580131840, "501383c5-b621-4352-a927-187732f03ca9",
     "2913a3c9-cacd-44db-a47e-90f19c3610a5"),
    ("SystemOS", "141-10617-235.dmg", 6322913280, "aa14e5ab-7756-44c8-b531-da8795b36354",
     "c78313fc-73c7-461d-a8a7-d3273e1b2b7b"),
)


def assemble(images, private, public, output, generation):
    for path in (images, private, public, output):
        if path.resolve().is_relative_to(ROOT):
            raise ValueError("keep local inputs and output outside the repository")
    if not 1 <= generation < 1 << 64 or output.exists():
        raise ValueError("specify a positive generation and a new output path")
    tools = runpy.run_path(str(ROOT / "kits/VerifiedRoot/tools/manifest.py"))
    anchor = tools["public_anchor"](public)
    cursor = 32 + 16 * len(MEDIA)
    entries = bytearray()
    for _, filename, size, container, _ in MEDIA:
        path = images / filename
        with path.open("rb") as src:
            h = src.read(4096)
        if (path.stat().st_size != size or len(h) != 4096 or
                struct.unpack_from("<4sIQ", h, 32) != (b"NXSB", 4096, size // 4096) or
                h[72:88] != uuid.UUID(container).bytes):
            raise ValueError("wrong 24B156 container " + filename)
        length = 544 + 32 * (size // 4096)
        entries.extend(struct.pack("<QQ", cursor, length))
        cursor += length
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        work = Path(temp)
        bundle = work / "root-policies.bin"
        with bundle.open("xb") as f:
            f.write(struct.pack("<8sQQQ", b"VROOTB01", 1, len(MEDIA), cursor))
            f.write(entries)
            for index, (name, filename, size, _, volume) in enumerate(MEDIA):
                part = work / name
                with (images / filename).open("rb") as src:
                    tools["make"](src, size, private, public, uuid.UUID(volume), generation, part)
                if (part / "trusted-key.bin").read_bytes() != anchor:
                    raise ValueError("owner key changed during packaging")
                with (part / "manifest.bin").open("rb") as src:
                    shutil.copyfileobj(src, f, 1024 * 1024)
                offset, length = struct.unpack_from("<QQ", entries, 16 * index)
                if f.tell() != offset + length:
                    raise ValueError("unexpected envelope size")
                print(f"{name} signed {size // 4096} blocks", flush=True)
        # Exclusive creation even if another invocation completed while signing.
        with bundle.open("rb") as src, output.open("xb") as dest:
            shutil.copyfileobj(src, dest, 1024 * 1024)
        print(f"VROOTB01 generation {generation}, {cursor} bytes. Storage layer only.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("images", "private", "public", "output"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--generation", required=True, type=int)
    assemble(**vars(parser.parse_args()))
