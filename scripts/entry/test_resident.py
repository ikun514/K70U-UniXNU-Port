# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_resident import check


def capture():
    lines = []
    for t in range(270000, 370000, 4000):
        for i, (name, fields) in enumerate([
                ("status", "active=18"),
                ("boot", "tries=5 ring=0 armed=5 wdt_ready=1"),
                ("data", "vst=1 stage=8 error=0 dirs=197"),
                ("progress", "timed=1 mismatches=0"),
                ("ioerrors", "ufserr=1 vrerr=0 bioerr=0 nospace=0"),
                ("spring", "sample_s=180 pid=30"),
                ("backboard", "sample_s=180 pid=65")]):
            lines.append(f"{name} uptime_ms={t+i} {fields}")
    return lines


class Resident(unittest.TestCase):
    def test_link(self):
        lines = capture()
        self.assertIn("95994 ms", check(lines))
        for bad in [lines[:70], lines + lines, lines[:14] + lines[49:], lines[:15]+lines[16:],
                    [r for r in lines if not r.startswith("spring ")]]:
            with self.assertRaises(ValueError):
                check(bad)

    def test_fallback(self):
        for field in ("wdt_ready=1", "armed=5", "sample_s=180", "pid=30", "vst=1",
                      "bioerr=0", "nospace=0", "mismatches=0"):
            with self.assertRaises(ValueError):
                check([r.replace(field, "pid=65" if field == "pid=30" else field+"1") for r in capture()])
