# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_scanout_copy import compare, report, measure_maps, map_report, steady_report


def fixture():
    for i in range(48):
        mode = int(i >= 4 and i % 4 in (1, 2))
        yield "MDIRTY", 0, i+1, 64 if i else 13234560, 1200 if mode else 3000
        yield "MDCOMP", 0, i+1, mode, int(bool(i))
        yield "MCOMMIT", (0xfffff010 + 5000*i) & 0xffffffff, i+1, 30, 3


def sealed(events):
    raw = b"K70U-F44:UFSIN!\n" + b"".join(
        f"[S]{name}: {tick:#x} {seq:#x} {a:#x} {b:#x}\n".encode()
        for name, tick, seq, a, b in events)
    return raw + f"F44:R5:{zlib.crc32(raw):08x}\n".encode()


class CopyTest(unittest.TestCase):
    def test_steady(self):
        rows = [r for r in fixture() if r[0] != "MDCOMP"]
        lines = list(steady_report(sealed(rows+[("MCOMMIT", 222, 128, 40, 3)])))
        self.assertEqual(lines[0], "first copy_us=3000 bytes_per_layer=13234560")
        self.assertIn("next n=47 copy_us=3000 bytes_per_layer=64 commit_gap_us=5000", lines[1])
        for invalid in [rows[:-1], rows[1:]+rows[:1], rows[:-1]+[("MCOMMIT", 100, 48, 50, 1)]]:
            with self.assertRaises(ValueError):
                list(steady_report(sealed(invalid)))

    def test_mapping(self):
        rows = []
        for seq in range(1, 49):
            mode = 0 if not 13 <= seq <= 36 else (1 if seq <= 15 else 2)
            rows.extend([("MDIRTY", 0, seq, 64 if seq > 1 else 13234560, 350 if mode == 2 else 1200),
                         ("MCOMMIT", (0xfffff010 + seq*3000) & 0xffffffff, seq, 45, 3),
                         ("MMAPIO", 0, seq, mode, (100 << 32) | 20)])
        lines = list(map_report(measure_maps(sealed(rows))))
        self.assertIn("keep n=24", lines[1])
        self.assertIn("reused n=21 map_us=100 copy_us=350 release_us=20 sum_us=470", lines[3])
        for i, pos, value in [(2, 3, 1), (38, 3, 2), (41, 3, 0), (43, 4, 1),
                              (42, 4, 3001), (80, 2, 28), (98, 4, 1 << 63)]:
            bad = list(rows)
            event = list(bad[i])
            event[pos] = value
            bad[i] = tuple(event)
            with self.assertRaises(ValueError):
                measure_maps(sealed(bad))
        with self.assertRaises(ValueError):
            measure_maps(sealed(rows[:-1]))

    def test_blocks(self):
        rows = list(fixture())
        result = report(compare(sealed(rows+[("MCOMMIT", 222, 128, 40, 3)])))
        self.assertIn("original n=22 median_us=3000", result[0])
        self.assertIn("quick n=22 median_us=1200", result[1])
        self.assertIn("median_commit_gap_us=5000", result[1])
        self.assertEqual(result[-1], "blocks=11 quick_wins=11 median_saved_us=1800")

    def test_invalid(self):
        rows = list(fixture())
        for index, pos, value in [(0, 3, 0), (10, 2, 8), (15, 3, 17), (16, 3, 0),
                                  (16, 4, 0), (17, 4, 2), (17, 3, 0), (17, 1, 0)]:
            bad = rows.copy()
            event = list(bad[index])
            event[pos] = value
            bad[index] = tuple(event)
            with self.assertRaises(ValueError):
                compare(sealed(bad))
        for raw in (sealed(rows[:-1]), sealed(rows + rows[:1]), sealed(rows)+b"x",
                    sealed(rows)+sealed(rows), sealed(rows).replace(b"0x40 ", b"0x50 ", 1)):
            with self.assertRaises(ValueError):
                compare(raw)
