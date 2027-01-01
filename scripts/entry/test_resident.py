# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_resident import check


def capture():
    lines = []
    for t in range(270000, 370000, 4000):
        phase = 180 + (t-270000)//10000*10
        for i, (name, fields) in enumerate([
                ("status", "active=18"),
                ("boot", "tries=5 ring=0 armed=5 wdt_ready=1"),
                ("data", "vst=1 stage=8 error=0 dirs=197"),
                ("progress", "timed=1 mismatches=0"),
                ("ioerrors", "ufserr=1 vrerr=0 bioerr=0 nospace=0"),
                ("spring", f"sample_s={phase} pid=30"),
                ("backboard", f"sample_s={phase} pid=65")]):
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

    def test_stale_or_restarted(self):
        lines = capture()
        for bad in [
            [r.split("sample_s=")[0]+"sample_s=180 pid=30" if r.startswith("spring ") else r for r in lines],
            [r.split("sample_s=")[0]+"sample_s=180 pid="+r.split("pid=")[1]
             if "sample_s=" in r else r for r in lines],
            [r.replace("sample_s=220 pid=65", "sample_s=220 pid=66") for r in lines],
            [r.replace("sample_s=240", "sample_s=210") for r in lines],
            [r.replace("sample_s=260", "sample_s=262") for r in lines],
        ]:
            with self.assertRaises(ValueError):
                check(bad)
        # The ten-second update may fall between the two USB requests.
        lines[26] = lines[26].replace("sample_s=190", "sample_s=180")
        self.assertIn("UI sampling advanced 90 s", check(lines))

    def test_fallback(self):
        for field in ("wdt_ready=1", "armed=5", "sample_s=180", "pid=30", "vst=1",
                      "bioerr=0", "nospace=0", "mismatches=0"):
            with self.assertRaises(ValueError):
                check([r.replace(field, "pid=65" if field == "pid=30" else field+"1") for r in capture()])
