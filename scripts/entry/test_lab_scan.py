# SPDX-License-Identifier: BSD-2-Clause-Patent
from pathlib import Path
import re
import unittest

from check_lab_scan import audit


def event(seq, flags=0, ms=300000):
    return f"31.40 K70U MSCAN {seq:010d} {flags:010d} {ms:010d}"


def split(seq, flags=0, ms=300000):
    return event(seq, flags, ms).replace("MSCAN", "MSCMP")


class ScanTest(unittest.TestCase):
    def test_acm_filter(self):
        # Exercise the actual host allowlist, including numeric field widths.
        code = Path(__file__).with_name("acm_monitor.ps1").read_text(encoding="utf-8-sig")
        pattern, = re.findall(r"\$line -match '([^']+)'", code)
        for name in ("WINDOW", "MSCAN", "MSCMP", "SWIPE", "AUTORET", "RGFRAME"):
            record = f"K70U {name} 0000000001 0000000002 0000000003"
            self.assertRegex(record, pattern)
            self.assertNotRegex(record[:-1], pattern)
            self.assertNotRegex(record + " extra", pattern)
        self.assertNotRegex("K70U UNKNOWN 0000000001 0000000002 0000000003", pattern)

    def test_single_packet(self):
        def packed(seq, bits=0, flags=0):
            return event((1 << 19) | (bits << 12) | seq, flags)
        rows = [packed(1), packed(16, 64, 1 << 17), packed(17, 0, (3 << 19) | 0xca0)]
        report = audit(rows, (17, 17), True)
        self.assertIn("preview_missing=1", report[0])
        self.assertIn("map=3 parity=1 lit_mask=0x0ca0", report[1])
        with self.assertRaisesRegex(ValueError, "late_only=1"):
            audit([packed(1, 4, 3 << 15)], require_split=True)
        for rows in ([event(1 << 20)], [packed(0)], [packed(1), split(1)],
                     [packed(1), event(2)], [event(1), packed(2)], [packed(1, 8)]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                audit(rows)

    def test_timelines(self):
        ok = [event(1), split(1), event(2, 1 << 17), split(2, 64)]
        self.assertIn("preview_missing=1", audit(ok, require_split=True)[0])
        self.assertIn("early_missing=1", audit([event(1), split(1, 32)])[0])
        for flags, pattern, message in ((0, 1, "early_only=1"),
                                        (1 << 15, 2, "history_only=1"),
                                        (3 << 15, 4, "late_only=1"),
                                        (3 << 15, 8, "all_different=1"),
                                        (1 << 16, 16, "preview_history=1")):
            with self.assertRaisesRegex(ValueError, message):
                audit([event(2, flags), split(2, pattern)], require_split=True)

    def test_split_rejection(self):
        for rows in ([event(1)], [split(1)], [event(1), split(1, 32)],
                     [event(1), split(1), event(2)], [event(1), split(1), split(1)],
                     [event(1), split(1, ms=0)], [event(1), split(2)], ["K70U MSCMP 1"],
                     [event(1), split(1, 128)], [event(1), split(1, 33)],
                     [event(1), split(1, 4)], [event(1), split(1, 64)],
                     [event(1, 1 << 17), split(1, 80)], [event(1), split(1, 16)]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                audit(rows, require_split=True)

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

    def test_home_map_pairs(self):
        def sample(seq, label, mask, flags=0):
            return event((1 << 19) | seq, (label << 19) | flags | mask)
        rows = [sample(16, 2, 0xa0), sample(17, 1, 0xe3), sample(32, 2, 0xa0),
                sample(33, 1, 0xe3), sample(49, 1, 0xa0)]
        self.assertEqual(audit(rows, (16, 49), map_pairs=True)[-1],
                         "even_map=2 odd_map=1 even_lit=0x00a0 odd_lit=0x00e3 lit_xor=0x0043 pairs=2")
        self.assertIn("pairs=1", audit(rows, (17, 49), map_pairs=True)[-1])
        with self.assertRaisesRegex(ValueError, "confirmed Home"):
            audit(rows, map_pairs=True)
        with self.assertRaisesRegex(ValueError, "incomplete MSCMP"):
            audit([event(16), event(17)], (16, 17), map_pairs=True)

    def test_map_pairs_exclusions(self):
        a = event((1 << 19) | 16, 2 << 19)
        for b in (event((1 << 19) | 17, 0), event((1 << 19) | 17, 2 << 19),
                  event((1 << 19) | 17, (1 << 19) | (1 << 18)),
                  event((1 << 19) | (64 << 12) | 17, (1 << 19) | (1 << 17)),
                  event((1 << 19) | 33, 1 << 19)):
            with self.subTest(b=b), self.assertRaisesRegex(ValueError, "no adjacent"):
                audit([a, b], (16, 33), map_pairs=True)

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
