# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_preview_scissors import compare, preview
from usb_debug import WIDTH, HEIGHT, png


def sample(box, ios=1):
    return ("=== CB ops=1 fused=0 ===\n"
            f"RP 1220x2712 fmt=4 ios={ios} afbc=0 ml=0 load=load store=1 disc=0 draws=1 "
            "clear=(0,0,0,0)\n"
            f"  D0 fs=sample vs=test sc=1({box})\n")


class PreviewScissors(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        pixels = bytearray(2 * WIDTH * HEIGHT)
        cls.before = png(pixels)
        for x, y in [(7, 224), (603, 751)]:
            pixels[2*(x+WIDTH*y)] = 1
        cls.after = png(pixels)

    def test_sample_coordinates(self):
        trace = "".join([sample("0,448,1216,1056", ios=0), sample("0,0,1220,2712"),
                         sample("0,448,1206,1056"), sample("0,448,1216,1056"),
                         sample("13,447,1194,1056"), sample("0,448,1216,1057")])
        bounds, rows, pixels, hits = compare(trace, self.before, self.after)
        self.assertEqual((bounds, rows, pixels), ((7, 224, 604, 752), 2, 2))
        self.assertEqual(hits, {(4, 0, 448, 1216, 1056): 1, (5, 13, 447, 1194, 1056): 1})

    def test_identical(self):
        with self.assertRaisesRegex(ValueError, "identical"):
            compare(sample("0,0,1220,2712"), self.before, self.before)

    def test_corruption(self):
        for data in (b"", self.before[:-1], self.before + b"x",
                     self.before[:50] + bytes([self.before[50] ^ 1]) + self.before[51:]):
            with self.assertRaises(ValueError):
                preview(data)
