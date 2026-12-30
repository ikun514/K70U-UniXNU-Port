# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only amplifier configuration parser tests."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
import aw_acf


def sample(version):
    width = aw_acf.WIDTH[version]
    start = 80+2*width
    b = bytearray(start+18)
    struct.pack_into("<I", b, 0, aw_acf.MAGIC)
    struct.pack_into("<4I", b, 52, 2*width, 2, 80, version)
    for i in range(2):
        pos = 80+i*width
        struct.pack_into("<I16x4H4I", b, pos, 0, i, 1, 0x34+i, 0, 7, 9, start+i*9, 0xa1)
        if width == 96:
            struct.pack_into("<I", b, pos+76, 0x1234)
    b[start:] = b"123456789"*2
    return b


class AcfTests(unittest.TestCase):
    def test_versions(self):
        for version in aw_acf.WIDTH:
            v, count, configs = aw_acf.inventory(sample(version))
            self.assertEqual((v, count), (version, 2))
            self.assertEqual({key[3] for key in configs}, {0x34, 0x35})

    def test_corruption(self):
        b = sample(1)
        b[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "checksum"):
            aw_acf.inventory(b)

    def test_range(self):
        b = sample(1)
        struct.pack_into("<I", b, 80+36, 0xfffffff0)
        with self.assertRaisesRegex(ValueError, "region"):
            aw_acf.inventory(b)


if __name__ == "__main__":
    unittest.main()
