# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_dock_samples import matches, reference
from usb_debug import HEIGHT, WIDTH, png


def capture(colors):
    buf = bytearray(2 * WIDTH * HEIGHT)
    for x, y, value in colors:
        offset = 2 * (y * WIDTH + x)
        buf[offset:offset+2] = value.to_bytes(2, "little")
    return png(buf)


class DockSamples(unittest.TestCase):
    def test_range_and_exact_match(self):
        home = capture([(0, 1159, 0xf800), (0, 1160, 0xf800),
                        (609, 1355, 0x07e0), (2, 1160, 0xffff)])
        points = reference(home)
        self.assertEqual(len(points), 2)
        self.assertEqual(matches(points, home), 2)
        self.assertEqual(matches(points, capture([(1, 1160, 0xf800), (609, 1355, 0x07e0)])), 1)
        self.assertEqual(matches(points, capture([(0, 1160, 0xf000)])), 0)
        with self.assertRaises(ValueError):
            matches(points, home[:-1])

    def test_no_dock_sample(self):
        with self.assertRaisesRegex(ValueError, "no chromatic"):
            reference(capture([(100, 30, 0xf800), (10, 1160, 0xffff)]))
