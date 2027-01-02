# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_live_conversions import audit


def row(t, attempts=8, presented=7, replaced=1, failed=0):
    return (f"rgcounts uptime_ms={t} frame={t} rtt_ms=1.2 attempts={attempts} "
            f"presented={presented} replaced={replaced} failed={failed}")


class LiveConversions(unittest.TestCase):
    def test_delta_excludes_startup(self):
        lines = [row(10), row(11), row(12, 9), row(15, 10, 9), row(16, 10, 9)]
        self.assertEqual(audit(lines), dict(span_ms=5, frames=5, attempts=2,
                                            presented=2, replaced=0, failed=0))

    def test_replacement_and_failure(self):
        lines = [row(10), row(11), row(15, 11, 8, 2, 1), row(16, 11, 8, 2, 1)]
        self.assertEqual(audit(lines)["failed"], 1)
        self.assertEqual(audit(lines)["replaced"], 1)

    def test_unsettled_or_invalid(self):
        for lines in ([], [row(10)], [row(11), row(12, 9, 8)],
                      [row(10), row(11), row(12, 9, 8)],
                      [row(10), row(11), row(12, 9), row(13, 9)],
                      [row(10), row(11), row(12, 41, 40)],
                      [row(10), row(11), row(12, 9, 8), row(13)],
                      [row(10), row(11), "rgcounts broken"]):
            with self.assertRaises(ValueError):
                audit(lines)
