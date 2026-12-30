# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
from types import SimpleNamespace
import unittest

from check_android_banks import validate
from window_profiles import PROFILES


def reg(start, size):
    return struct.pack(">QQ", start, size)


def node(name, **props):
    return SimpleNamespace(name=name, properties=props, children=[])


class AndroidBanks(unittest.TestCase):
    def setUp(self):
        cells = dict.fromkeys(("#address-cells", "#size-cells"), struct.pack(">I", 2))
        self.tree = node("", **cells)
        self.blocks = bytearray(22552)
        struct.pack_into("<7Q", self.blocks, 0, 2, 0x100000000, 0xbfffe000, 0,
                         0x1c0000000, 0x17d600000, 1)
        ram = node("memory@40000000", reg=reg(0x40000000, 12 << 30), mblock_info=self.blocks)
        pools = node("reserved-memory", ranges=b"", **cells)
        self.dynamic = node("dynamic", **{"alloc-ranges": reg(0x80000000, 0xc0000000)})
        pools.children = [node("dramc", reg=reg(0x1bfffe000, 8192)), self.dynamic]
        self.tree.children = [ram, pools]
        self.io = ("130000000-1bfffdfff : System RAM\n  13d000000-13fffffff : reserved\n"
                   "1c0000000-33d5fffff : System RAM\n  32d310000-33bdfffff : reserved\n")

    def test_banks(self):
        for profile in PROFILES.values():
            self.assertEqual(validate(self.tree, self.io, profile), (2, 2, 1))

    def test_bad_ranks(self):
        struct.pack_into("<Q", self.blocks, 48, 0)
        with self.assertRaises(ValueError):
            validate(self.tree, self.io, PROFILES[7744])

    def test_dynamic(self):
        for val in (b"", reg(0x13fffffff, 0x4000002), reg(0x1c2000000, 1), reg(1, (1 << 64)-1)):
            self.dynamic.properties["alloc-ranges"] = val
            with self.assertRaises(ValueError):
                validate(self.tree, self.io, PROFILES[7744])

    def test_nested(self):
        changed = self.io + "  300000000-300000fff : reserved\n"
        validate(self.tree, changed, PROFILES[6208])
        for io in (changed, "", "00000000-00000000 : System RAM", self.io + "invalid"):
            with self.assertRaises(ValueError):
                validate(self.tree, io, PROFILES[7744])


if __name__ == "__main__":
    unittest.main()
