# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
from check_rgha import audit

PROBE = """probe 1 uptime 25 jobs 4 frames 2
RGHA_BEGIN
RGHA src=9792 dst=4992 cs=176 groups=153x678
RGHA submit_wait_us=10 readback_sync_us=11
RGHA pixels=3308640 bad=0 padding=303744 corrupt=0 source_rows_changed=0
RGHA PASS path=IOAcceleratorES rc=0
RGHA_RC=0
"""

METER = """csfstage uptime_ms=20 stage=4 frame=2 shared_bytes=16777568
csflive uptime_ms=21 jobs=4 successful=4 failed=0 large=1 frame=2
csfstage uptime_ms=30 stage=5 frame=2 shared_bytes=16777392
csflive uptime_ms=31 jobs=5 successful=5 failed=0 large=1 frame=2
"""


class Readback(unittest.TestCase):
    def test_single_job(self):
        self.assertIn("job=5 frame=2", audit(PROBE, METER))

    def test_invalid_probe(self):
        for original, wrong in (("bad=0", "bad=1"), ("corrupt=0", "corrupt=1"),
                                ("source_rows_changed=0", "source_rows_changed=1"),
                                ("RGHA_RC=0", ""), ("RGHA_BEGIN", "RGHA_BEGIN\nRGHA_BEGIN"),
                                ("uptime 25", "uptime 32")):
            with self.subTest(original=original), self.assertRaises(ValueError):
                audit(PROBE.replace(original, wrong), METER)

    def test_invalid_meter(self):
        for original, wrong in (("stage=5", "stage=6"), ("failed=0", "failed=1"),
                                ("successful=5", "successful=4"), ("16777392", "16777384"),
                                ("uptime_ms=31", "uptime_ms=2"), ("stage=5 frame=2", "stage=5 frame=3")):
            with self.subTest(original=original), self.assertRaises(ValueError):
                audit(PROBE, METER.replace(original, wrong))


if __name__ == "__main__":
    unittest.main()
