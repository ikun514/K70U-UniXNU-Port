# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_icon_context import FORMATS, verify


def sample(round_up, gray_failure=False):
    yield "MALI_RC=0"
    for tag, (bpc, bpp) in FORMATS.items():
        src = {32: "2002", 64: "1101", 8: "0"}[bpp]
        yield f"format={tag} source={src} bpc={bpc} bpp={bpp}"
        for half in (56, 58, 59, 60, 64):
            for scale in (2, 3):
                lo, hi = half*scale//2, (half*scale+1)//2
                side = hi if round_up else lo
                yield f"format={tag} halfpoints={half} scale={scale} direct={lo}:1,{hi}:1"
                if gray_failure and tag == "gray8":
                    yield "wrapper=0 canvas=0 output=0x0 info=0 bpc=0 bpp=0"
                else:
                    fmt = "1101 bpc=16 bpp=64" if tag.startswith("p3-") else "1 bpc=8 bpp=32"
                    yield f"wrapper=1 canvas=1 output={side}x{side} info={fmt}"
    yield "cases=70 passed=60" if gray_failure else "cases=70 passed=70"
    yield "ICON_RC=4" if gray_failure else "ICON_RC=0"


class IconTests(unittest.TestCase):
    def test_fractional(self):
        for up in (False, True):
            result = verify("\n".join(sample(up)))
            self.assertEqual(len(result), 7)
            self.assertEqual(result["alpha8"][1], 88 + up)

    def test_conversion_control(self):
        rows = []
        for line in sample(True):
            if line.startswith("format=alpha8 source="):
                rows.append("gray_to_bgra colors=1 wrapper=1 canvas=1 output=89x89")
            rows.append(line)
            if " source=" in line:
                tag = line.split()[0].split("=")[1]
                rows.append(f"descriptor={tag} has_space=1 model=0 mask=0 alpha=0")
        text = "\n".join(rows)
        self.assertEqual(len(verify(text)), 7)
        for a, b in (("colors=1", "colors=0"), ("descriptor=gray8", "descriptor=alpha8"),
                     ("gray_to_bgra", "missing"), ("ICON_RC=0", "ICON_RC=5")):
            with self.assertRaises(ValueError):
                verify(text.replace(a, b, 1))

    def test_gray_control(self):
        lines = []
        for line in sample(True, True):
            if line.startswith("format=alpha8 source="):
                lines.append("gray_to_bgra colors=1 wrapper=1 canvas=1 output=89x89")
            lines.append(line)
            if " source=" in line:
                tag = line.split()[0].split("=")[1]
                model = {"gray8": 0, "alpha8": -1}.get(tag, 1)
                mask = int(model == -1)
                alpha = (2 if "bgra8" in tag else 1) if model == 1 else 0
                lines.append(f"descriptor={tag} has_space={1-mask} model={model} mask={mask} alpha={alpha}")
        text = "\n".join(lines)
        self.assertEqual(verify(text, gray_control=True)["gray8"], ("0", None, []))
        with self.assertRaises(ValueError):
            verify(text)
        with self.assertRaises(ValueError):
            verify(text, reproduce_gray8=True)
        for a, b in (("model=0", "model=1"), ("mask=1", "mask=0"), ("colors=1", "colors=0"),
                     ("output=89x89\nformat=alpha8", "output=88x88\nformat=alpha8"),
                     ("wrapper=0", "wrapper=1"), ("ICON_RC=4", "ICON_RC=0")):
            with self.subTest(a=a), self.assertRaises(ValueError):
                verify(text.replace(a, b, 1), gray_control=True)

    def test_reproduce_gray8(self):
        text = "\n".join(sample(True, True))
        with self.assertRaises(ValueError):
            verify(text)
        with self.assertRaises(ValueError):
            verify("\n".join(sample(True)), reproduce_gray8=True)
        self.assertEqual(verify(text, reproduce_gray8=True)["gray8"], ("0", None, []))
        for a, b in (("wrapper=0", "wrapper=1"), ("ICON_RC=4", "ICON_RC=0"),
                     ("passed=60", "passed=70"), ("89x89", "88x88"), ("info=1 ", "info=2 "),
                     ("gray8 source=0", "gray8 source=7"), ("88:1,89:1", "88:0,89:1")):
            with self.subTest(b=b), self.assertRaises(ValueError):
                verify(text.replace(a, b, 1), reproduce_gray8=True)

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
