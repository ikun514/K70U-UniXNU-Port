# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
from check_conversion_log import audit, snapshot
from usb_debug import CONVERSION_OPS, OPS


def group(events, t=5000):
    events = [*events, *[(0, 0)] * (24 - len(events))]
    for i, name in enumerate(CONVERSION_OPS):
        (a, b), (c, d) = events[2*i:2*i+2]
        yield (f"{name} uptime_ms={t+i} frame=1 rtt_ms=0.9 "
               f"word0={a} us0={b} word1={c} us1={d}")


OFFER = (1 << 24 | 9792, 1_000_000)
REPLACE = (14 << 24 | 9792, 2_000_000)
PULSE = (128 << 24 | 3 << 22 | 820, 2_020_120)
RESULT = (20 << 24 | 1, 2_030_000)


class ConversionLogTest(unittest.TestCase):
    def test_header_and_submission(self):
        self.assertEqual([v for v in OPS.values() if 170 <= v <= 181], list(range(170, 182)))
        r = audit([*group([OFFER]), *group([OFFER, REPLACE, PULSE, RESULT], 7000)])
        self.assertEqual(r["replaced_ms"], [1000])
        self.assertEqual(r["full_pulse"], [1])
        self.assertEqual(r["elapsed_ms"], [30])
        self.assertEqual(audit(group([OFFER, RESULT]))["full_pulse"], [])

    def test_missing_or_incoherent(self):
        for events in ([], [OFFER], [REPLACE], [RESULT, PULSE], [OFFER, (0, 0), RESULT],
                       [OFFER, PULSE, PULSE, RESULT], [(1, 0)], [(0, 1)], [(1 << 32, 1)],
                       [OFFER, (128 << 24 | 4000000, PULSE[1]), RESULT]):
            with self.subTest(events=events), self.assertRaises(ValueError):
                audit(group(events))
        for changed in ([*group([OFFER]), *group([REPLACE], 6000)], list(group([OFFER]))[1:],
                        [*group([OFFER]), *group([OFFER], 4000)],
                        [*group([OFFER]), *list(group([OFFER, RESULT], 6000))[:1]]):
            with self.assertRaises(ValueError):
                snapshot(changed)
