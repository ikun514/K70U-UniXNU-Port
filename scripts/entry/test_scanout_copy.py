# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_scanout_copy import compare, report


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
