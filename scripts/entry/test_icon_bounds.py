# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import tempfile
import unittest

from check_icon_bounds import audit
from usb_debug import WIDTH, HEIGHT, png


class BoundsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.index = self.folder / "captures.tsv"
        self.index.write_text("1\t4\t4\n2\t7\t4\n3\t8\t4\n", encoding="ascii")

    @classmethod
    def setUpClass(cls):
        raw = bytearray(WIDTH * HEIGHT * 2)
        for x, y in [(350, 283), (417, 335), (418, 347), (350, 351)]:
            raw[2*(y*WIDTH+x)] = 1
        cls.preview = png(raw)

    def test_uses_presentation_parity_with_reuse(self):
        (self.folder / "frame-4.png").write_bytes(self.preview)
        counts, saved = audit(self.folder, (7, 8), (384, 317))
        self.assertEqual(saved, 1)
        self.assertEqual(counts, {(p, (350, 418, 283, 336)): 1 for p in (0, 1)})
        self.assertEqual(audit(self.folder, (4, 8), (227, 317))[0],
                         {(0, ()): 2, (1, ()): 1})

    def test_reject_gaps_outside_dedup_and_corruption(self):
        (self.folder / "frame-4.png").write_bytes(self.preview)
        for center in [(384, 108), (384, 1315), (33, 317), (577, 317)]:
            with self.assertRaises(ValueError):
                audit(self.folder, (4, 8), center)
        with self.assertRaises(ValueError):
            audit(self.folder, (4, 5), (384, 317))
        for line in ("2\t7\t-1", "2\t7\t8", "2\t7\t6", "2\t4\t4", "0\t7\t4"):
            self.index.write_text("1\t4\t4\n" + line + "\n3\t8\t4\n", encoding="ascii")
            with self.assertRaises(ValueError):
                audit(self.folder, (4, 8), (384, 317))
        self.index.write_text("1\t4\t4\n2\t7\t4\n", encoding="ascii")
        for broken in (self.preview[:-1], self.preview + b"x", self.preview[:55] + b"x" + self.preview[56:]):
            (self.folder / "frame-4.png").write_bytes(broken)
            with self.assertRaises(ValueError):
                audit(self.folder, (4, 7), (384, 317))
