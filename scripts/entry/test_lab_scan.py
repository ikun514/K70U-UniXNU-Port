# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_lab_scan import audit


def event(seq, flags=0, ms=300000):
    return f"31.40 K70U MSCAN {seq:010d} {flags:010d} {ms:010d}"


class ScanTest(unittest.TestCase):
    def test_pairs(self):
        lines = ["unrelated", event(1, 1 << 17), event(6),
                 event(32, (2 << 19) | (1 << 18) | 0xca0),
                 event(33, (3 << 19) | (1 << 18) | 0x4ca0)]
        summary, first, second = audit(lines, (32, 33))
        self.assertIn("RGhA=2 BGRA=2 adjacent=1 preview_checked=3 unavailable=1", summary)
        self.assertIn("map=2 parity=0 lit_mask=0x0ca0 green=0", first)
        self.assertIn("map=3 parity=1 lit_mask=0x0ca0 green=1", second)
        self.assertEqual(len(audit(lines)), 1)
        with self.assertRaisesRegex(ValueError, "no same-frame samples"):
            audit(lines, (1, 1))
        self.assertIn("map=unknown", audit(lines, (6, 6))[1])

    def test_invalid(self):
        for lines in ([], [event(1, 1 << 17)], [event(1, 1 << 15)], [event(2, 1 << 16)],
                      [event(2, 3 << 16)], [event(1, 1 << 31)], [event(9)], [event(4096)],
                      [event(0)], [event(1), event(1)], [event(4), event(3)],
                      [event(2), event(3, ms=1)], ["K70U MSCAN 1"]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                audit(lines)
        for interval in ((4, 1), (0, 2), (32, 48), (1,), ()):
            with self.subTest(interval=interval), self.assertRaises(ValueError):
                audit([event(3)], interval)
