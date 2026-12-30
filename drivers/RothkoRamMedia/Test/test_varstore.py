# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Synthetic APFS checkpoint rings for the read-only Android verifier."""
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts/entry"))
import check_varstore as vs


def nx(xid, base=16, count=4, uuid=vs.UUID_BYTES):
    data = bytearray(vs.SIZE)
    struct.pack_into("<Q", data, 16, xid)
    struct.pack_into("<4sIQ", data, 32, b"NXSB", vs.SIZE, vs.BLOCKS)
    data[72:88] = uuid
    struct.pack_into("<IIQ", data, 104, count, 0, base)
    words = struct.unpack_from("<1022I", data, 8)
    mod = 0xffffffff
    total = sum(words)
    weighted = sum(i * v for i, v in enumerate(reversed(words), 1))
    struct.pack_into("<II", data, 0, mod - (total + weighted) % mod,
                     mod - (-weighted) % mod)
    return bytes(data)


class CheckpointTests(unittest.TestCase):
    def setUp(self):
        self.pages = {(vs.FIRST - 256, 1): vs.MARKER,
                      (vs.FIRST, 1): nx(1),
                      (vs.FIRST + 16, 4): nx(33) + nx(21) + nx(36, uuid=bytes(16)) +
                      nx(55)[:-1] + bytes([1])}

    def inspect(self):
        return vs.inspect(lambda block, count: self.pages[block, count])

    def test_ring_wrap_and_invalid_entries(self):
        self.assertEqual(self.inspect(), (2, 33))

    def test_invalid_descriptor_bounds_stop_before_read(self):
        for base, count in ((0, 4), (16, 0), (vs.BLOCKS - 2, 4), (16, 4097)):
            with self.subTest(base=base, count=count), self.assertRaises(ValueError):
                self.pages[vs.FIRST, 1] = nx(1, base, count)
                self.inspect()

    def test_incomplete_ring(self):
        self.pages[vs.FIRST + 16, 4] = nx(33)
        with self.assertRaises(ValueError):
            self.inspect()

    def test_read_guard(self):
        with patch.object(vs, "root") as root:
            for start, count in ((vs.FIRST - 256, 2), (vs.FIRST - 1, 1),
                                 (vs.FIRST + vs.BLOCKS - 1, 2)):
                with self.assertRaises(ValueError):
                    vs.read(start, count)
            root.assert_not_called()


if __name__ == "__main__":
    unittest.main()
