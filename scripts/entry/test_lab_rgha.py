# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_lab_rgha import audit


def event(step, value, stamp=2000):
    return f"1,08 K70U RGFRAME {step:010d} {value:010d} {stamp:010d}"


OFFER, MATCH = event(1, 9792), event(20, 6, 2090)
PULSE = "MCOMMIT sequence=6 nonblack=100 pulse=3 us32=2090999"


class RghaTest(unittest.TestCase):
    def test_success(self):
        log = [event(11, 0), OFFER, event(12, 9792), MATCH,
               event(1, 9984, 2100), event(22, 7, 2200)]
        r = audit(log, [PULSE])
        self.assertEqual(r["attempts"], 4)
        self.assertEqual(r["matched"], [6])
        self.assertEqual(r["full_pulse"], [6])
        self.assertEqual(r["elapsed_ms"], [90])
        self.assertEqual(r["discarded_ms"], [100])
        self.assertEqual(r["replaced_ms"], [])
        self.assertEqual(r["pitch"], [9792])

    def test_replace_unclaimed(self):
        newer = event(14, 9984, 2060)
        r = audit([OFFER, newer, MATCH], [PULSE])
        self.assertEqual(r["pitch"], [9984])
        self.assertEqual(r["elapsed_ms"], [30])
        self.assertEqual(r["replaced_ms"], [60])
        self.assertEqual(r["discarded_ms"], [])
        self.assertEqual(r["attempts"], 2)
        self.assertEqual(r["full_pulse"], [6])
        for log in ([newer, MATCH], [OFFER, newer], [OFFER] + [newer] * 8 + [MATCH]):
            with self.assertRaises(ValueError):
                audit(log)
        with self.assertRaises(ValueError):
            audit([OFFER, newer, MATCH], [PULSE.replace("2090999", "2059999")])

    def test_stale_lock_frame(self):
        log = [event(1, 9792, 201530), event(12, 9792, 421715), event(22, 4, 421878)]
        self.assertEqual(audit(log)["discarded_ms"], [220348])
        log[1] = event(14, 9792, 421715)
        r = audit(log)
        self.assertEqual(r["replaced_ms"], [220185])
        self.assertEqual(r["discarded_ms"], [163])

    def test_nonzero_is_not_dual(self):
        self.assertIsNone(audit([OFFER, MATCH])["full_pulse"])
        for row in (PULSE.replace("pulse=3", "pulse=1"), PULSE.replace("=100", "=0"),
                    PULSE.replace("sequence=6", "sequence=7")):
            self.assertEqual(audit([OFFER, MATCH], [row])["full_pulse"], [])
        self.assertEqual(audit([OFFER, event(21, 6)], [PULSE])["matched"], [])

    def test_mixed_pulse_records(self):
        for rows in ([PULSE, PULSE], [PULSE[:-4]], [PULSE.replace("2090999", "2091000")],
                     [PULSE.replace("2090999", "1999999")]):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                audit([OFFER, MATCH], rows)

    def test_missing_or_invalid_records(self):
        for log in ([], [OFFER], [MATCH], [OFFER, OFFER], [OFFER, MATCH, MATCH],
                    [OFFER, event(20, 1, 1999)], [event(1, 9791), MATCH],
                    [OFFER, MATCH, event(1, 9792, 2090), MATCH],
                    [event(2, 0)] * 9, [event(14, 0)], [event(3, 1)], [MATCH[:-1]]):
            with self.subTest(log=log), self.assertRaises(ValueError):
                audit(log)
