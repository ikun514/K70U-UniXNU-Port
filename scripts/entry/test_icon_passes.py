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

    def test_unusable_reports(self):
        lines = capture(0, 2) + capture(20, 4)
        for bad in (lines[:-1], lines[1:], lines + capture(40, 1),
                    lines[:12], lines + capture(40, 50_000_001),
                    lines + capture(30, 5), lines + [lines[0], "status"]):
            with self.assertRaises(ValueError):
                summary(bad)
