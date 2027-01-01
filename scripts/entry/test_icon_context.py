# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_icon_context import FORMATS, verify


def sample(round_up):
    yield "MALI_RC=0"
    for tag, (bpc, bpp) in FORMATS.items():
        yield f"format={tag} source=2002 bpc={bpc} bpp={bpp}"
        for half in (56, 58, 59, 60, 64):
            for scale in (2, 3):
                lo, hi = half*scale//2, (half*scale+1)//2
                side = hi if round_up else lo
                yield f"format={tag} halfpoints={half} scale={scale} direct={lo}:1,{hi}:1"
                yield f"wrapper=1 canvas=1 output={side}x{side} info=2002 bpc=8 bpp=32"
    yield "cases=70 passed=70"
    yield "ICON_RC=0"


class IconTests(unittest.TestCase):
    def test_fractional(self):
        for up in (False, True):
            result = verify("\n".join(sample(up)))
            self.assertEqual(len(result), 7)
            self.assertEqual(result["alpha8"][1], 88 + up)

    def test_incomplete_and_duplicate(self):
        rows = list(sample(False))
        for bad in (rows[:-1], rows[:4]+rows[6:], rows+rows, rows[:3]+rows[2:]):
            with self.assertRaises(ValueError):
                verify("\n".join(bad))

    def test_bad_case(self):
        text = "\n".join(sample(False))
        for a, b in (("88:1,89:1", "88:1,89:0"), ("canvas=1", "canvas=0"),
                     ("88x88", "89x88"), ("88x88", "90x90"), ("bpp=32", "bpp=16"),
                     ("ICON_RC=0", "ICON_RC=4"), ("passed=70", "passed=69")):
            with self.subTest(b=b), self.assertRaises(ValueError):
                verify(text.replace(a, b, 1))
