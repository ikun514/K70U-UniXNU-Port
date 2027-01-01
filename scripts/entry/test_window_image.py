# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Tiny synthetic LZMA and FFS sections for the board publisher check."""
from importlib.util import find_spec
import lzma
import unittest
from uuid import UUID

RAM = "27b5f6fd-07f9-4ed1-8738-57762e02c283"
BOOT = "1b64af87-8415-4b57-9b16-680d70913b9f"


def driver(guid, version, token):
    protocol = UUID(f"373bb4{version}-3c38-4179-a285-ab25d64abe50").bytes_le
    body = protocol + token
    head = UUID(guid).bytes_le + bytes([0, 0, 7, 0]) + (24+len(body)).to_bytes(3, "little") + b"\0"
    return head + body + bytes(-len(body) % 8)


def section(drivers):
    volume = UUID(RAM).bytes_le + bytes(8) + drivers
    compressed = lzma.compress(volume, format=lzma.FORMAT_ALONE)
    guid = UUID("ee4e5898-3914-4259-9d6e-dc7bd79403cf").bytes_le
    return (24+len(compressed)).to_bytes(3, "little") + b"\2" + guid + b"\x18\0\1\0" + compressed


@unittest.skipUnless(find_spec("lz4") and find_spec("pyfatfs"), "image packaging dependencies")
class PublisherTests(unittest.TestCase):
    def test_matched(self):
        from check_window_image import check_publishers
        for size, version in ((4160, 62), (6208, 61), (7744, 63)):
            pair = driver(RAM, version, b"mblock_info") + driver(BOOT, version, b"rothko-map")
            check_publishers(section(pair), size)

    def test_metal_pairing(self):
        import struct
        from unittest.mock import patch
        from check_window_image import check_metal_fileset
        digests = [bytes([i]*20) for i in range(1, 7)]
        owner = {"verify_metal_bundle": lambda folder: digests[-1].hex(),
                 "validate": lambda addon, **flags: [d.hex() for d in digests]}
        header = struct.pack("<5I", 4, 20, 44, 68, 92) + bytes(72) + struct.pack("<I16sI", 2, bytes(16), 6)
        records = [h + bytes((2, 0, 0, 0)) for h in digests]
        cache = header + b"".join(records)
        addon = b"test-addon"
        kernel = b"MTLPLUG\0MTLMNT\0/usr/libexec/metal_surface\0" + addon
        with patch("check_window_image.runpy.run_path", return_value=owner):
            check_metal_fileset(kernel, cache, addon, "external")
            for bad in (cache[:-1], cache+b"extra", cache[:-24]+records[0],
                        cache[:-4]+bytes(4), cache[:-1]+b"\1", cache[:19]):
                with self.assertRaises(ValueError):
                    check_metal_fileset(kernel, bad, addon, "external")
            for bad in (kernel[:-1], kernel[1:]):
                with self.assertRaises(ValueError):
                    check_metal_fileset(bad, cache, addon, "external")

    def test_stale_and_malformed(self):
        from check_window_image import check_publishers
        ram = driver(RAM, 62, b"mblock_info")
        boot = driver(BOOT, 62, b"rothko-map")
        old = driver(RAM, 61, b"")
        good = section(ram+boot)
        for bad, size in ((section(old+boot), 4160),
                          (section(old+driver(BOOT, 61, b"rothko-map")), 6208),
                          (section(ram+driver(BOOT, 61, b"rothko-map")), 4160),
                          (section(ram+ram+boot), 4160), (section(boot), 4160),
                          (good[:-1], 4160), (good+good, 4160)):
            with self.subTest(size=size, length=len(bad)), self.assertRaises(ValueError):
                check_publishers(bad, size)


if __name__ == "__main__":
    unittest.main()
