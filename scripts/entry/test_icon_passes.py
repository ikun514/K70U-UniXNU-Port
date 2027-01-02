# SPDX-License-Identifier: BSD-2-Clause-Patent
import contextlib
import io
import unittest
from unittest.mock import patch

from check_icon_passes import summary
import usb_debug as usb


def capture(start, count):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        for i, name in enumerate(usb.ICON_FIELDS):
            with patch.object(usb, "command", return_value=(10, start + i, (i, i, i, count))):
                usb.execute(None, name)
    return out.getvalue().splitlines()


class IconReports(unittest.TestCase):
    def test_wire_order(self):
        self.assertEqual([usb.OPS[k] for k in usb.ICON_FIELDS], list(range(158, 170)))
        self.assertEqual(sum(158 <= v <= 169 for v in usb.OPS.values()), 12)
        meta, row = summary(capture(0, 0) + capture(20, 1) + capture(40, 4))
        self.assertEqual((meta["first_ms"], meta["last_ms"], meta["updates"]), (20, 51, 2))
        self.assertEqual(row["icother"]["completed"], 4)
        self.assertEqual(row["icformat"]["half"], 8)

    def test_display_bounds(self):
        self.assertEqual(len(usb.OPS), len(set(usb.OPS.values())))
        for name, op, expected in (
            ("icbounds", 182, "prepared=6 expanded=4 prepared204=3 expanded204=2"),
            ("icclip", 183, "draws204=6 scissor204=4 top608=3 bottom672=2"),
        ):
            self.assertEqual(usb.OPS[name], op)
            out = io.StringIO()
            with contextlib.redirect_stdout(out), patch.object(
                    usb, "command", return_value=(10, 11, (6, 4, 3, 2))):
                usb.execute(None, name)
            self.assertTrue(out.getvalue().strip().endswith(expected))

    def test_area_groups(self):
        def pages(start, count, n):
            with contextlib.redirect_stdout(out := io.StringIO()), patch.object(
                    usb, "command", return_value=(10, start + 12, (n, n, n, n))):
                usb.execute(None, "icbounds")
                usb.execute(None, "icclip")
            return capture(start, count) + out.getvalue().splitlines()
        first, second = pages(0, 2, 1), pages(20, 4, 3)
        meta, row = summary(first + second, areas=True)
        self.assertEqual((meta["updates"], row["icbounds"]["prepared"]), (2, 3))
        self.assertNotIn("icbounds", summary(first + second)[1])
        for bad in (first[:-1] + second, first + second[:-2], first + pages(20, 4, 0),
                    pages(0, 2, 0) + pages(20, 4, 0), first + second + [second[-1]]):
            with self.assertRaises(ValueError):
                summary(bad, areas=True)

    @staticmethod
    def descriptors(start, count, mask=1, high=2, outside=0):
        with contextlib.redirect_stdout(out := io.StringIO()):
            for name, words in (
                ("icbounds", (2, 1, 1, 0)), ("icclip", (2, 1, 1, 0)),
                ("icmask", (mask, 0, 1, 0)), ("icview", (high, outside, 3, 2)),
                ("iclayout", (1, 2, 3, 4)), ("ictypes", (4, 3, 2, 1)),
            ):
                with patch.object(usb, "command", return_value=(10, start + 12, words)):
                    usb.execute(None, name)
        return capture(start, count) + out.getvalue().splitlines()

    def test_descriptor_pages(self):
        self.assertEqual([usb.OPS[k] for k in usb.FORMAT_FIELDS], list(range(184, 188)))
        first = self.descriptors(0, 2)
        second = self.descriptors(20, 4, mask=9, high=(1 << 23) | 2)
        meta, row = summary(first + second, formats=True)
        self.assertEqual(meta["format_ids"], "0,3,48,97,119")
        self.assertEqual(row["icview"]["override"], 3)
        self.assertEqual(row["iclayout"]["missingVa"], 4)
        self.assertEqual(row["ictypes"]["rgba8"], 4)
        self.assertNotIn("icmask", summary(first + second, areas=True)[1])

    def test_origin_pages(self):
        self.assertEqual([usb.OPS[k] for k in usb.ORIGIN_FIELDS], list(range(188, 192)))
        def with_origins(start, count, v):
            with contextlib.redirect_stdout(out := io.StringIO()):
                for name, words in (
                    ("icorig", (v, v + 1, v + 2, v + 3)),
                    ("icrt204", (v, v + 1, v, v + 2)),
                    ("icbindpx", (v + 4, v + 1, v + 1, v + 2)),
                    ("icbindfmt", (v, v + 2, v + 1, v + 1)),
                ):
                    with patch.object(usb, "command", return_value=(10, start + 16, words)):
                        usb.execute(None, name)
            return self.descriptors(start, count) + out.getvalue().splitlines()
        first, second = with_origins(0, 2, 1), with_origins(20, 4, 3)
        meta, row = summary(first + second, origins=True)
        self.assertEqual(meta["format_ids"], "0,48,97")
        self.assertEqual(row["icorig"]["replace"], 5)
        self.assertEqual(row["icrt204"]["repzero"], 5)
        self.assertEqual(row["icbindpx"]["color"], 5)
        self.assertEqual(row["icbindfmt"]["halfnz"], 4)
        self.assertNotIn("icorig", summary(first + second, formats=True)[1])

    def test_glass_page(self):
        self.assertEqual([usb.OPS[k] for k in usb.GLASS_FIELDS], [192])
        def with_glass(start, count, v):
            with contextlib.redirect_stdout(out := io.StringIO()):
                for name, words in (
                    ("icorig", (v, v + 1, v + 2, v + 3)),
                    ("icrt204", (v, v + 1, v, v + 2)),
                    ("icbindpx", (v + 4, v + 1, v + 1, v + 2)),
                    ("icbindfmt", (v, v + 2, v + 1, v + 1)),
                    ("icglass", (v + 10, v + 5, 0, 0)),
                ):
                    with patch.object(usb, "command", return_value=(10, start + 20, words)):
                        usb.execute(None, name)
            return self.descriptors(start, count) + out.getvalue().splitlines()
        first, second = with_glass(0, 2, 1), with_glass(20, 4, 3)
        meta, row = summary(first + second, glass=True)
        self.assertEqual(meta["format_ids"], "0,48,97")
        self.assertEqual(row["icglass"]["offscreenRp"], 13)
        self.assertEqual(row["icglass"]["computeDisp"], 8)
        self.assertEqual(row["icglass"]["pipeFail"], 0)
        self.assertEqual(row["icglass"]["afbcTex"], 0)
        self.assertNotIn("icglass", summary(first + second, origins=True)[1])

    def test_invalid_descriptors(self):
        first, second = self.descriptors(0, 2), self.descriptors(20, 4)
        for bad in (first[:-4] + second, first + second[:-1], first + self.descriptors(20, 4, mask=2),
                    first + self.descriptors(20, 4, high=4), first + self.descriptors(20, 4, mask=1 << 24),
                    first + self.descriptors(20, 4, high=1 << 24)):
            with self.assertRaises(ValueError):
                summary(bad, formats=True)
        empty = [x.replace("fmt0=1", "fmt0=0").replace("fmt48=1", "fmt48=0")
                 .replace("fmt96=2", "fmt96=0") for x in first + second]
        with self.assertRaisesRegex(ValueError, "descriptor evidence"):
            summary(empty, formats=True)
        outside = [x.replace("outside=0", "outside=1") for x in empty]
        self.assertEqual(summary(outside, formats=True)[0]["format_ids"], "outside")

    def test_unusable_reports(self):
        lines = capture(0, 2) + capture(20, 4)
        for bad in (lines[:-1], lines[1:], lines + capture(40, 1),
                    lines[:12], lines + capture(40, 50_000_001),
                    lines + capture(30, 5), lines + [lines[0], "status"]):
            with self.assertRaises(ValueError):
                summary(bad)
