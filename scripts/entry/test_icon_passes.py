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

    def test_unusable_reports(self):
        lines = capture(0, 2) + capture(20, 4)
        for bad in (lines[:-1], lines[1:], lines + capture(40, 1),
                    lines[:12], lines + capture(40, 50_000_001),
                    lines + capture(30, 5), lines + [lines[0], "status"]):
            with self.assertRaises(ValueError):
                summary(bad)
