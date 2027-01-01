# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_compute_regions import PASSES, verify, verify_client
from test_compute_backend import LOG
from test_mali_resident import events, sealed


def fixture():
    rows = [("MSURFIO",4,3,0), *events((0,0)+(1,)*6,9)]
    lines = LOG.splitlines()[:-2]
    for i in range(8):
        t = 1000*(i+1)
        rows.extend([("MENTRY",i+1,t,t+10), ("MPOST",i+1,t+20,t+30),
                     ("MRUN",i+1,t+40,t+840+i), ("MRETURN",i+1,t+850,t+860)])
        if i >= 2:
            inc, rect = PASSES[i-2]
            lines.extend([f"REGION fence={i+1} inc={inc} rect={rect}", LOG.splitlines()[-2]])
    return rows, "\n".join(lines + ["MALI_RC=0"])


class RegionTests(unittest.TestCase):
    def test_cache_pairs(self):
        rows, log = fixture()
        rows = [("MSYNCMAP", 0, 0, 0) if r[0] == "MSYNCMAP" else r for r in rows]
        policies = iter(("nc", "wb", "wb", "nc", "wb", "wb"))
        lines = [r.replace("inc=1", "inc=4") for r in log.splitlines() if not r.startswith("SURFACE ")]
        log = "\n".join(r.replace("backing=mmap", "backing="+next(policies))
                         if r.startswith("PASS linear") else r for r in lines)
        self.assertEqual(verify_client(log, "cache"), [1000]*6)
        for invalid in (log + "\n" + log, log.replace("bad=0", "bad=1", 1),
                        log.replace("MALI_RC=0", "MALI_RC=1"), log.replace("fence=7", "fence=8")):
            with self.assertRaises(ValueError):
                verify_client(invalid, "cache")
        service = next(i for i, row in enumerate(rows) if row[0] == "MALISVC")
        for invalid in (11, 64, 75 | 128):
            rows[service] = ("MALISVC", 1, invalid, 1)
            with self.assertRaisesRegex(ValueError, "MALISVC flags"):
                verify(sealed(rows), log, "cache")
        rows[service] = ("MALISVC", 1, 75, 1)
        self.assertEqual(verify(sealed(rows), log, "cache")[0], list(range(800, 808)))
        for a, b in (("backing=nc", "backing=wb"), ("inc=4", "inc=1"), ("sync=1", "sync=0")):
            with self.assertRaises(ValueError):
                verify(sealed(rows), log.replace(a, b, 1), "cache")
        with self.assertRaises(ValueError):
            verify(sealed(rows+[("MSURFIO", 1, 3, 0)]), log, "cache")

    def test_passes(self):
        rows, log = fixture()
        raw = sealed(rows)
        times, _, waits = verify(raw, log, "mmap")
        self.assertEqual(times, list(range(800,808)))
        self.assertEqual(waits,[1000]*6)
        for a, b in (("inc=4", "inc=1"), ("fence=8", "fence=7"), ("1098", "1096"),
                     ("bad=0", "bad=1"), ("wait_us=1000", "wait_us=800"),
                     ("corrupt=0", "corrupt=1"), ("sync=1", "sync=2")):
            with self.subTest(b=b), self.assertRaises(ValueError):
                verify(raw, log.replace(a, b, 1), "mmap")
        for bad in (rows[1:], rows[:-1], rows+rows):
            with self.assertRaises(ValueError):
                verify(sealed(bad),log,"mmap")
